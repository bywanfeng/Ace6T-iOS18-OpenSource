# R62 软重启复核

**R61-12 的首个异常退出进程是 backboardd。** 机主反馈在切换深色模式后发生软重启。日志能确认异常抛出后的终止链和桌面重新启动，尚不能定位抛出方或证明深色模式触发了这次异常。本轮仅改进离线分析和下一次的现场采集。

## R61 事件顺序

PLR110、D74AP、22G100，归档 `27dd9857c1e9f76d`。下表只统计终态 `xnu.log`，按 LF 分行，偏移从 0 开始。未叠加 `live.log`。

| 行号 | 字节偏移 | 记录 |
|---:|---:|---|
| 4908201 | 951586802 | backboardd PID 62 因 SIGABRT 退出 |
| 4908202–4908204 | 951586847 | 当前线程的 8 帧，缓存滑移量 0x13854000 |
| 4908207 | 951587108 | 新 backboardd PID 1296 执行 |
| 4908221–4908222 | 951587801 | runningboardd PID 26 对 SpringBoard PID 418 发出 SIGKILL，随后记录退出 |
| 4908228 | 951588174 | 新 SpringBoard PID 1298 执行 |

最后一条 FXUI 的回调时刻是设备单调时钟 1132.832788 秒，崩溃前最近的 GPU 等待记录始于 1749.397932 秒。两者相差 616.565144 秒。即使内核记录持续，此时也缺用户态的切换动作和异常正文。该差值没有测量卡顿时长。开机时 SpringBoard PID 27 的 SIGABRT 是另一事件。

## 八帧定位

校验同包系统缓存 UUID 和独立本地符号表 UUID。第一帧保留采样 PC，其余返回地址减 4，定位 arm64 调用指令。先用 `LC_FUNCTION_STARTS` 检验边界，再按起点匹配导出表或 `.symbols`。第 2、6、7 号返回地址恰落在下一个函数起点，直接套最近导出名会误判。

| 帧 | 去滑移 PC | 解析位置 | 命中函数 |
|---:|---|---|---|
| 0 | 0x1d3a001dc | 0x1d3a001dc | __pthread_kill +0x8 |
| 1 | 0x18abe20ac | 0x18abe20a8 | abort +0x78 |
| 2 | 0x20cf6d5a0 | 0x20cf6d59c | abort_message +0x80 |
| 3 | 0x20cf5bf10 | 0x20cf5bf0c | demangling_terminate_handler +0x154 |
| 4 | 0x18013fbf8 | 0x18013fbf4 | _objc_terminate +0x98 |
| 5 | 0x20cf6c8b4 | 0x20cf6c8b0 | std::__terminate +0xc |
| 6 | 0x20cf6fe1c | 0x20cf6fe18 | __cxxabiv1::failed_throw +0x54 |
| 7 | 0x20cf6fdc4 | 0x20cf6fdc0 | __cxa_throw +0x58 |

核对 0x20cf6fdb8 的分支及跳板，命中 `_Unwind_RaiseException`。返回后 `__cxa_throw` 调用 `failed_throw`，经终止处理器到达 `abort`。仅凭这段路径无法区分未捕获的异常与展开失败，`_objc_terminate` 参与也不足以确定异常语言。原版通用退出探针限 8 帧，缺少第 9 帧起的调用者。这里没有证据将异常归因于 GPU、图标、内存压力或某个具体框架。

## R62 采集变化与回归

[专项补丁](../port-full74/device/patches/xnu/plr-backboard-abort.patch)保留既有通用 PC 记录。每次引导仅首次 backboardd SIGABRT 额外用 `backtrace_user` 记录当前退出线程的最多 32 个地址。独立槽保证更早的其他信号不会抢占，保留 SpringBoard 的原有四槽和 SIGBUS 处理。没有新增异常正文、堆对象及其他进程读取，也没有改变信号处置。

新头 `PLR BBabort v1` 含进程、信号、程序基址、滑移、实际帧数 n、读取错误 err 和截断标记 trunc。按相同 PID 与 `PLR BBpc v1` 的 i 合并，每行携带 4 帧，末行只使用小于 n 的索引。缺行保留空位，禁止把下一行地址前移。若未取到抛出函数之外的帧，或调用者属于未定位的映像，仍应报告定位不足。

在项目根目录或隔离副本运行以下只读复核。需要本地 R61 归档及已存在的 SystemOS.raw.dmg 和随盘符号表。脚本核对镜像和终态日志的完整 SHA-256，仅输出固定系统符号与代码位置。

```sh
python3 -B tools/tests/r62/test-respring.py
```

上述复核通过。另在隔离根目录用 [test-bbabort.py](../tools/tests/r62/test-bbabort.py) 对已生成的内核源副本执行零模糊应用和 arm64e 对象编译，得到 179,240 字节的 exception.o。原编译配方有两条缺失头文件目录警告。ASan 和 UBSan 主机测试覆盖 8 组，包含读取失败、部分帧、32 帧上限、截断、重复信号、并发争用及已占用的通用槽。实际输出经本地采集模式每段 7 字节回放后逐字节一致。已在 [R62 实包反提](R62-checks.json)中核实两种记录标记和补丁顺序。未验证真机栈深或异常消失。
