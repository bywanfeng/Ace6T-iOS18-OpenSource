# 第 35 轮 · SpringBoard 收到来自 backboardd 进程上下文的 SIGKILL

实发 [4045aa59611fb99e](out/4045aa59611fb99e/boot.json)，D74AP 22G100。2026 年 12 月 18 日，Mac [原始串口文件](out/4045aa59611fb99e/xnu.log)最终共 39,025 字节、537 行。首次终止前显示完成三帧。用户看到苹果标志一直未变，机身接近待机温度。未取得 PID 205 的桌面或退出证据。

## 时间线

时间为 Mac 收到日志的时刻，串口缓冲会影响间隔。[双端回执](out/4045aa59611fb99e/transfer-summary.json)确认三卷 38 段共 8,659,980,407 字节全部校验通过。

| 时间 | 实机记录 |
|---|---|
| 10:54:38.728 | [PID 26 执行 SpringBoard](out/4045aa59611fb99e/live.log#L1012) |
| 10:55:01.453 | [原厂看门狗服务打开成功](out/4045aa59611fb99e/xnu.log#L432)，stage=6、mac=0、opens=1、last=0 |
| 10:55:02.291 | [PID 60 执行 backboardd](out/4045aa59611fb99e/live.log#L1035) |
| 10:55:43.664 | [第一帧复制成功](out/4045aa59611fb99e/live.log#L1078)，14,427,360 字节 |
| 10:55:47.299 | [内核记录 SIGKILL](out/4045aa59611fb99e/live.log#L1123)，目标 PID 26，当前进程为 60/backboardd，ns=0、code=0 |
| 10:55:47.310 | PID 26 [按信号 9 退出](out/4045aa59611fb99e/xnu.log#L528)，3 次换帧和队列完成，失败 0 次 |
| 10:55:47.372 | [PID 205 重新执行 SpringBoard](out/4045aa59611fb99e/live.log#L1130)，距退出记录 62 毫秒 |
| 10:55:56.260 | [PID 1 计数到 +160 秒](out/4045aa59611fb99e/live.log#L1133)，尚无 panic 或重启回执 |
| 11:05:09.301 | PLR110XNU 的 [EP0 标准 GET_STATUS](out/4045aa59611fb99e/analysis/ep0-status.jsonl) 超时，耗时 1800.2 毫秒 |
| 11:06:10.995 | [USB 串口断开](out/4045aa59611fb99e/live.log#L1134)，距最后一行约 615 秒。[采集进程正常结束](out/4045aa59611fb99e/worker-once.json) |
| 11:06:46 | Mac 再次识别到 PLR110 的有线 Android ADB。本次未复查槽位或解锁状态 |

## 现在能确定的范围

- [Data 初始化](out/4045aa59611fb99e/xnu.log#L133)为 pinned=261632 KiB、cap=1048576 KiB，[挂载和身份核对返回 0](out/4045aa59611fb99e/xnu.log#L212)。截至第 537 行，未见上轮 disk3 的空间错误或 Data 分配拒绝。上限生效，实际占用量未知。[触控仍未获得 SPI 总线](out/4045aa59611fb99e/xnu.log#L222)。
- [本轮信号记录位置](out/4045aa59611fb99e/source/device/patches/xnu/plr-service-exit.patch#L162)读取 current_proc() 和传入的 signal_reason。没有附带原因对象时两个数也会打印为 0。此次可以确定处理 SIGKILL 的进程上下文，无法从这两个数判断触发条件。
- [退出线程的栈](out/4045aa59611fb99e/xnu.log#L529)按 [22G100 缓存索引](evidence/init-173749/cache22.py)减去 0x8cfc000。最外层 0x220f1986c 对应 `-[CCSModuleRepository _queue_filterModuleMetadataByAssociatedBundleAvailability:]` 的 +0x34，方法表入口 0x220f19838。它在筛选关联应用可用的控制中心模块，经 BSCollectionFilter 回调进入 CoreServices，顶帧位于 `__ulock_wait2+8`。该线程当时在等锁，不能据此认定死锁或确定谁持有锁。
- [两轮间隔和栈地址](out/4045aa59611fb99e/analysis/springboard.json)显示，从 backboardd 执行到首个 SpringBoard 退出，第 34 轮约 52.1 秒，第 35 轮约 45.0 秒。两轮均在首次复制画面后几秒退出。尚无证据证明固定超时。
- [独立计数线程](out/4045aa59611fb99e/source/device/package/PlrVolumeProvider.cpp#L135)原定每 20 秒输出到 +300 秒。从 +180 秒起的记录都缺失。[采集器](out/4045aa59611fb99e/source/xnuusb.py#L49)的 900 秒、64 MiB 限额均未触及。
- [设备端 USB 线程](out/4045aa59611fb99e/source/device/package/PlrUsbLog.c#L66)同时处理 EP0 和日志。控制器轮询失败会进入状态 3 并退出，后续日志不再入队。因此 EP0 无响应与串口沉默可能有同一个原因，不能据此判定整机停机。第 35 轮未取得该线程的最终状态。

## 下一轮要区分的调用

对照本机 D74AP 22G100 的 `/usr/libexec/backboardd`，两个直接调用 `_kill` 并传入信号 9 的位置如下。第 35 轮只有接收方栈。后续若采到 `PLR kill(2)`，先核对目标和发送进程，再将该发送进程的 LR 或返回地址减去同一行的主镜像基址。若地址不匹配，保留原始栈，不能强行归入其中一条路径。

| 相对主镜像的返回地址 | 所在代码块 | 关联方法 |
|---|---|---|
| `+0x7aea8` | `0x10007ae1c` | `terminateShellWithJobLabel:` |
| `+0x7bf50` | `0x10007be50` | `_lock_blockSystemApp` |
