# 第 44 轮实机 · SpringBoard 连续以 SIGABRT 退出

[实发镜像 b8145b2954e53478](out/b8145b2954e53478/boot.json) · [原始日志](out/b8145b2954e53478/xnu.log) · [Mac 采集摘要](out/b8145b2954e53478/boot-summary.txt) · [时间与符号核对](evidence/springboard-44/trace.txt)

Mac 收到 143,337 字节。最后一次收件为 02:06:17，随后串口断开，[后台程序记录退出码 7](out/b8145b2954e53478/worker-once.json)。首报直发保留了触发服务和最后一次退出原因，后续服务表截断。未确认真机恢复状态、桌面或触控交互。

## 先后关系

| 实机事件 | 依据 |
| --- | --- |
| 三卷校验完成，IOAcceleratorES 匹配一个，PID 1 映射缓存返回 0 | [固件回执](out/b8145b2954e53478/boot-result.json)、[内核 158–235 行](out/b8145b2954e53478/xnu.log#L158-L235) |
| PID 27 执行 SpringBoard，PID 60 执行 backboardd，IOKit 归静成功 | [442–505 行](out/b8145b2954e53478/xnu.log#L442-L505) |
| 首次 CPU 拷贝、原队列退队和 S3910 驱动接入 | [526–544 行](out/b8145b2954e53478/xnu.log#L526-L544)。T125 已完成 7 帧，至 [T300](out/b8145b2954e53478/xnu.log#L1528-L1533) 仍为 7 帧，拒绝和失败计数均为 0。未看到传感器接触或按下松开。 |
| SpringBoard 首次异常退出 | [710 行](out/b8145b2954e53478/xnu.log#L710)，[首栈 787–791 行](out/b8145b2954e53478/xnu.log#L787-L791)。共 15 个不同 PID，均有状态 6 的退出请求。后 14 次从执行到退出的 Mac 收件间隔中位数 0.821 秒，含缓冲。 |
| 看门狗尝试处置时已查不到 SpringBoard 的 PID | [1207–1212 行](out/b8145b2954e53478/xnu.log#L1207-L1212)与[1421–1427 行](out/b8145b2954e53478/xnu.log#L1421-L1427)。两次处置意图不等于两次成功杀进程。 |
| 首报明确点名 SpringBoard | [1538–1551 行](out/b8145b2954e53478/xnu.log#L1538-L1551)。backboardd 开启监控后 190 秒未成功报到，0 induced crashes，最后以 SIGNAL 6 退出。backboardd 已成功应答 27 次，thermalmonitord、CommCenter、audiomxd 最后一轮完整记录也有应答。 |

## 已知异常路径和证据缺口

用[本地解析](evidence/springboard-44/trace.py)对第一个退出栈按该行 cacheSlide 0x5a28000 去偏移。首帧使用实际 PC，其余帧用返回地址前一条指令确定函数归属。第 8 帧返回地址 0x20cf6fdc4 正好落在下一函数的起点，调用点 0x20cf6fdc0 在 __cxa_throw 中。栈经过 libc++abi 和 libobjc，最后是 abort、__pthread_kill。支持未处理异常导致进程退出。异常类型、正文和原始调用者仍然缺失。仅凭这些帧无法判断来自 Objective-C 还是 C++ 代码。

[另一份 T130 活动栈](out/b8145b2954e53478/xnu.log#L866-L915)属于 PID 265。当时主线程在 CoreFoundation 的 __CFStringHash，上层有 UIKitCore、SpringBoard 和 FrontBoardServices。这份采样早于该 PID 退出。它不能补到 PID 27 的 8 帧之后。Data 报内容保护类不可用的消息也没带 SpringBoard 的调用关系。当前无法据此归因。

下一轮优先复用现有的首次服务退出采样，仅增加 SpringBoard 异常栈深度，保留 __cxa_throw 以上的调用点和可用的异常摘要。保留原看门狗、温控与卷内容。自动摘要中的“待确认传感器接触”仅表示缺少输入记录，首要故障以首条 panic 和退出栈为准。

[另一次离线模拟](evidence/rehearsal-44/services.json)在 launchd 首次报到后投递首个系统调用边界的中断时命中 PLR watchdog，未到 SpringBoard。该模型此前长时间没有投递中断。它与本轮真机 userspace watchdog timeout 的触发路径不同，不能混用。
