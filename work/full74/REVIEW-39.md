# 第 39 轮 · WD1 到期触发内核 panic

机主指定的合并触控版 [b3139bbcf57788af](out/b3139bbcf57788af/boot.json)，PLR110、D74AP 22G100。机主没有看到苹果标志。红米两张照片确认了 CPU 0 上的 kernel_task 线程 1398 进入 panic。实发代码将触发点锁定在 **PlrWatchdogClock 的 WD1 到期分支**。尚不能据此解释第 36 至 38 轮的停留。

## 证据

- [传卷回执](out/b3139bbcf57788af/transfer-summary.json)确认 38 段、8262 块、8,659,980,407 字节。Mac 在接口关闭后等待 libusb 退出超时，随后[收到 XNU 日志](out/b3139bbcf57788af/live.log#L595-L603)。该超时发生在整卷通过校验后。
- [早期看门狗提示](out/b3139bbcf57788af/live.log#L777-L780)也见于第 37、38 轮。[服务打开成功](out/b3139bbcf57788af/xnu.log#L451-L453)，请求与注册 ID 一致，权限返回 0。SpringBoard、backboardd 和 lsd 已执行。最后一轮主机采样时间为 15:00:06 至 15:00:16 JST。[T120](out/b3139bbcf57788af/live.log#L1093-L1102) 的软件回调 22 次进入、22 次返回。vnode 数量 4865，目标 66560，空闲 3654。显示尝试次数为 0，未收到首帧完成回执。
- SPI4 的[板级许可成功](out/b3139bbcf57788af/xnu.log#L103)。[触控工作线程](out/b3139bbcf57788af/source/device/package/PlrTouchTransport.cpp#L184-L196)在首帧完成后才申请实际硬件。未收到 S3910 启动、DMA 或触点记录。不能认定触控已运行。
- Mac 共收到 [34,001 字节、502 行](out/b3139bbcf57788af/xnu.log)，末尾没有 panic 原文。同一次 T120 采样的 VFS 与 panel 两行在主机端相隔 9.551 秒，含输出与 USB 缓冲时间，无法直接当成看门狗回调间隔。
- [照片 140211](logs/panel/IMG_20261218_140211.preview.jpg)和[照片 140222](logs/panel/IMG_20261218_140222.preview.jpg)显示同一调用栈。下方的 90 秒表示 panic 后的看门狗设置。最后启动的扩展 IOMobileGraphicsFamily 没有出现在致错调用链上。[USB 断开](out/b3139bbcf57788af/xnu-usb.json)时刻为 15:02:24 JST，不能据此判定手机已恢复。

## 如何定位 WD1

从这轮 boot.img 内嵌 FAT 读回内核，核对归档的 [kernel-extent](out/b3139bbcf57788af/source/kernel-extent.json) 和 [collection](out/b3139bbcf57788af/source/collection.json)。未剥离内核 SHA-256 与 native_sha256 一致。内核集合中 com.apple.kernel 的 __TEXT_EXEC 起点为 0xfffffff00b7cc000，原生符号文件对应起点为 0xfffffff00728c000。两个起点相差 0x4540000。将照片中的 LR 减去该差值和 4 字节，逐项符号化。

[13 帧完整结果](out/b3139bbcf57788af/analysis/watchdog-backtrace.json)显示 thread_call_thread → thread_call_invoke → PlrWatchdogClock::tick → 冷分支 → panic。LR 0xfffffff00c04564c 对应调用点 0xfffffff007b05648。[上一条指令](out/b3139bbcf57788af/analysis/watchdog-tick.dis#L116-L119)将参数设为 1，且已对照实发内核指令。通道 0 的调用点在其后。照片中 mach_absolute_time 与最后一条带设备计数的 launchd 事件相距约 15.1 秒，未记录当时 WD1 的旧值、实际期限及回调间隔。

## 板级计数错误与修正

22G100 原驱动的[常规设置](evidence/watchdog-065801/wdt-named.txt#L2815-L2845)使用 WD0 预警和 WD1 复位。常规配置为约 5 秒预警、10 秒到期，另有启动与 panic 阶段的配置。[中断处理](evidence/watchdog-065801/wdt-named.txt#L1618-L1628)经[虚函数槽 170](evidence/watchdog-065801/0xfffffff007ae78f0.table#L171)进入[两路清零](evidence/watchdog-065801/wdt-named.txt#L2796-L2809)。[第 39 轮的板级实现](out/b3139bbcf57788af/source/device/package/PlrWatchdog.cpp#L49-L71)先更新 WD0，派发回调，再更新 WD1。若回调清零两路，刚才经过的时间会再次计入已清零的 WD1。

从实发镜像对照 D74AP 原始驱动，常规时限、预警编程、中断调用、应答及复位等[七处代码](out/b3139bbcf57788af/analysis/driver-clock.json)与底包相同。系统原驱动继续负责决定何时喂狗。板级代码负责提供苹果驱动期待的寄存器和时钟，未操作高通物理看门狗。

第 40 轮只修改 [PlrWatchdog.cpp](../../port-full74/device/package/PlrWatchdog.cpp)。按 [qemu-t8030 的双通道顺序](https://github.com/TrungNguyen1909/qemu-t8030/blob/fa4834b399c1bd03c941762c2183d7dd108ad4fd/hw/watchdog/apple_wdt.c#L96-L130)先以同一时刻判定真实到期，随后才允许 WD0 发中断，回调后不补计旧时间。保留 D74AP 原驱动、19.2 MHz 时基、原驱动配置的期限和真实超时保护。调度改用 [XNU 定时器中断分发](https://github.com/apple-oss-distributions/xnu/blob/xnu-11417.140.69/osfmk/kern/thread_call.h#L77-L82)，不再等同组普通工作线程。若再次到期，panic 首行包含通道、原计数、增量、期限及回调计数。

[定向回放](evidence/panic-39/clock-order.py)直接提取两份 advance 函数，使用同一组定时器输入和原驱动的清零行为。[结果](evidence/panic-39/clock-order.log)如下。

| 输入 | 旧版 | 修正版 |
|---|---|---|
| 第 6 秒收到一次延迟的预警，回调清零后每秒采样 | 清零后 WD1 又记入 6 秒，第 10 秒误报到期 | 清零后为 0，第 10 秒只累计 4 秒，第 11 秒正常再次喂狗 |
| 始终没有喂狗 | 未对照 | 第 10 秒触发到期 |
| 同一次采样同时跨过预警和到期门槛 | 未对照 | 第 10 秒先执行到期保护 |

这是可复现的实现缺陷。现场没有第 6 秒才收到预警的直接证据。定时器中断模式仍需实机确认回调耗时和稳定性，长时间屏蔽中断仍可能导致真实到期。未延长看门狗期限，未禁用 watchdogd。首帧前的日志延迟也没有直接锁定到滚屏，故保留显示代码。未验证桌面、触控或本轮 ColorOS 恢复。
