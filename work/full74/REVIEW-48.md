[07:45:35 照片](logs/panel/IMG_20261219_074535.jpg)记录了第 48 轮 e51b760fd43c93ab 的首条内核 panic。CPU2 报 watchdogd[109] exited，namespace 2，subcode 0x5，对应 SIGTRAP。屏幕上 WDT stage=1、registered=0、opens=0，显示 swap=0。下方 120 秒是复位延时，照片未证明已经回到 ColorOS。

[Mac 回执](out/e51b760fd43c93ab/worker-once.log)确认 38 段、8262 块、8659980407 字节通过整卷校验。XNU 启动 [SpringBoard](out/e51b760fd43c93ab/xnu.log#L464) 与 [backboardd](out/e51b760fd43c93ab/xnu.log#L540)，没有首帧。串口共收到 38381 字节，结束前依次记录 [PID 51](out/e51b760fd43c93ab/xnu.log#L522)、[102](out/e51b760fd43c93ab/xnu.log#L530)、[109](out/e51b760fd43c93ab/xnu.log#L559) 找不到 watchdog KEXT 服务后退出。日志到 PID 109 的 core 文件写入失败为止。panic 原文仅在照片中。

[第 48 轮就绪判定](out/e51b760fd43c93ab/source/ArmCpu/ArmCpu.cpp#L762)在 XNU 等待所有核心上线之前读取诊断步骤。22G100 的 [ml_processor_register](../ios18/xnu/osfmk/arm64/machine_routines.c#L1715) 在注册时启动副核，[processor_boot](../ios18/xnu/osfmk/kern/processor.c#L1159)允许它们并行完成。原驱动在注册返回后重写未初始化状态，辅助线程随后把步骤写回 3。[CPU1、3、4](out/e51b760fd43c93ab/xnu.log#L206) 实际已有定时器和核间中断，步骤却显示 3。该判定触发提前返回，调度器未收到完成通知。[看门狗代码](out/e51b760fd43c93ab/source/device/package/PlrWatchdog.cpp#L195)因 all-ready=0 提前退出，AppleARMWatchdogTimer 已加载但没有注册 IOWatchdog 服务。

第 49 轮把初始状态设置移到注册之前，取消辅助线程回写步骤 3。保留逐核失败码，在所有注册完成后调用一次 [XNU 调度器的在线检查](../ios18/xnu/osfmk/kern/sched_prim.c#L8267)。它会等每颗副核到位，并通过 [processor_wait_for_start](../ios18/xnu/osfmk/kern/processor.c#L850) 核实在线状态。仍要求八核和调度器完成标记才发布看门狗资源。未改超时、温控、系统卷或 watchdogd。

[旧版](evidence/smp-49/R48-replay.json)和[修正版](evidence/smp-49/R49-replay.json)的主机重放抽取实际启动辅助函数和看门狗前半段。复现相同步骤分布的一种时序下，旧版不调用调度器完成函数，修正版调用一次并到达注册前的第 2 阶段。模拟 PSCI 失败仍阻止发布。重放使用模拟调度和 IOKit，实际核心启动先后顺序没有逐核时间戳，未据此推断真机已修好。

[另一个故障](out/e51b760fd43c93ab/xnu.log#L184)是 GMU 启动状态 3。[驱动等待固件初始化](out/e51b760fd43c93ab/source/A829/Ace6tA829GmuDdr.cpp#L236)时，结果寄存器仍为零，未进入 HFI 和绘制，A829 未就绪。此轮无帧率或触控结论。后续实机先看 all-ready=1、WDT stage=4 和 stage=6、opens=1、last=0，再看首帧和触控。

第 49 轮[候选镜像 09406ad70f746669](out/09406ad70f746669/boot.img)通过[成品回读](evidence/smp-49/build.json)。[Mac 模拟](evidence/smp-49/result.json)中独立 DarwinBoot 路径完成整卷校验，第二个虚拟核心进入 start_cpu。早期 DXE 模型仍缺 SMEM。八核并发与看门狗服务注册待实机确认。
