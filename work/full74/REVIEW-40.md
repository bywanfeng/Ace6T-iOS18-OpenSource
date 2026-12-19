# 第 40 轮实机结果与第 41 轮改动

第 40 轮实发[合并触控版 0c702d3ca96ce41f](out/0c702d3ca96ce41f/boot.json)。机主看到苹果标志与静止的 T170。主机也停在 T170。没有可交互桌面或本轮恢复结果的证据。

## 这次走到哪

- [16 时 09 分整卷通过](out/0c702d3ca96ce41f/live.log#L594)，[回执](out/0c702d3ca96ce41f/transfer-summary.json)记录 38 段、8262 块、8,659,980,407 字节。空白 RAM Data 的 22G100 偏好返回 0。SpringBoard 26、backboardd 60、lsd 103、迁移服务 106 和 217 均有执行记录。
- [软件看门狗打开成功](out/0c702d3ca96ce41f/xnu.log#L461)。到 T170 为止 33 次回调均返回。未收到上一轮 WD1 panic 或 SpringBoard 被杀的记录。早期的 panic flow 提示之后还有 429 行。
- [首次 CPU 拷贝、退队和触控](out/0c702d3ca96ce41f/xnu.log#L563-L576)都取得回执。SPI4 和独立 DMA 映射成功，S3910 的 start 返回 0，IOHIDEventDriver 打开设备。三次提交均完成退队。没有真实手指报告或桌面点击证据。
- 最后一行日志是[已完成的 disk3 事务统计](out/0c702d3ca96ce41f/live.log#L1205)，距首帧拷贝 12.155 秒，不能据此认定 APFS 阻塞。随后 [EP0 一次请求超时](out/0c702d3ca96ce41f/analysis/ep0-status.jsonl)，[串口断开](out/0c702d3ca96ce41f/xnu-usb.json)，实收 44,191 字节、609 行。

## 等的是哪把锁

[两次采样](out/0c702d3ca96ce41f/analysis/wait-window.json)相隔 10 秒，SpringBoard 首线程的上下文切换数保持 442，等待类型为 10，调用栈相同。路径从控制中心模块的关联应用筛选进入 CoreServices，最后通过 libsystem_platform 等待用户锁。[D74AP 22G100 调用点](evidence/lock-40/wait-path.txt#L120-L130)在 0x182946e30 取地址，调用返回点为 0x182946e40。[交叉引用](evidence/lock-40/coreservices.txt#L1-L5)确认锁位于 CoreServices 的 __bss，去滑移地址 0x1ed72b888。[复核脚本](evidence/lock-40/coreservices.py)直接读取原系统共享缓存。

libsystem_platform 的[等待路径](evidence/lock-40/wait-path.txt#L32-L63)使用操作码 2，即 UL_UNFAIR_LOCK。此版 [XNU](../../port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree/.cache/xnu-work/bsd/kern/sys_ulock.c#L479-L492)在当前 task 内解析另一个线程。可归属到 SpringBoard 内部。旧采样未保存线程 ID 或锁的 owner，无法从事后日志点名。lsd 首线程的类型 16 是工作循环同步等待，该进程仍有一个可运行线程。是否有持锁线程正等 lsd 的回复还需证据。[Trogdor k26](https://github.com/chiba233/Trogdor-ipadOS/blob/dc4041a8c0d3f411eb39ae9a38971764322c4bbd/docs/hardware-tests.md#L1032-L1035)也观察到 lsd 主线程等待与其他线程可运行并存。

## 为什么两个出口一起停止

| 实发采样 | PID 1 调用 | 定时器中断 G | 看门狗回调 | USB 轮询 | vnode 数 |
|---|---:|---:|---:|---:|---:|
| [T160](out/0c702d3ca96ce41f/xnu.log#L577-L587) | 30347 | 41256 | 31/31 | 14230 | 8425 |
| [T170](out/0c702d3ca96ce41f/xnu.log#L597-L609) | 40023 | 46313 | 33/33 | 16379 | 15658 |

等锁期间还有 5,057 次定时器中断、2,149 次 USB 轮询和 9,676 次 PID 1 调用。SpringBoard 的等待本身不能解释同期全机停顿。单核配置下，[屏幕 T 与 G 的显示采样](out/0c702d3ca96ce41f/source/device/package/PlrVolumeProvider.cpp#L134-L152)依赖 IOSleep 唤醒，[USB 和 EP0](out/0c702d3ca96ce41f/source/device/package/PlrUsbLog.c#L138-L158)依赖同核定时唤醒的另一条线程。调度受阻或丢失唤醒都能产生相同表象。旧 G 由 T 的线程读取，T 停止后无法单独证明硬中断停了。未见 CPU SLEEP，系统休眠断言也不能排除 CPU 空闲等待。

## 第 41 轮合并方案

1. [定时器补丁](../../port-full74/device/patches/xnu/plr-idle-timer.patch)只复用 [Nuwa 同版 XNU 两个条件](https://github.com/pubglite55/UniXNU-nuwa/blob/3a90d559b9b390a7382b094af158eec246d3623c/patches/xnu-11417/arm64-hotpath-cache-idle.patch#L141-L165)。ArmCpu 默认将空闲唤醒延迟注册为零。进入空闲时保留原定时器，退出时没有临时期限就不再重编程。保留临期判断、正常 WFI、WFE、系统电源管理和看门狗。idle 为累计跳过的空闲改写次数，drain 为单次连续处理中断数的峰值。idle 若始终为 0，这段路径就无法解释当次停顿。
2. 进度行上方的 H 由 PPI 27 对应的 rtclock_intr 在完成正常 timer_intr 后直接写入。只在单核、文字区匹配且有已完成的静止画面时更新，最多每秒一次，0 至 9 循环。无控制台锁、USB 操作或动态分配。代价是一次最多写 4096 字节显示内存。T 卡而 H 连续变化可确认定时器仍被处理，优先查线程调度。H 也静止则要同时考虑中断处理、关中断区间、唤醒和显示写入条件。单张照片不足以判定。T300 结束时解除标记。
3. [等待链采样](../../port-full74/device/package/PlrBootSample.c)改为第一帧被观察到时、5 秒后、10 秒后，共三次。仅在单 CPU 且调度锁已取得、关中断和等待状态稳定时调用此版 XNU 的两处只读 stackshot 查询。先输出 PLR link 的 tid、owner、hint、cslock、req、上下文切换次数及累计 CPU 时间，再在锁外取等待线程栈。cslock=1 表示当前等待对象与本轮静态锁相同，req=1 表示工作循环正在请求线程。owner=0 不证明没有持锁者。最多在同一进程的 32 个线程内跟踪四层，PLR owner 列出去滑移地址，PLR runnable 补报可运行的 lsd 工作线程。按相同 tid 比较 cpu 的 Mach 时间增量。各线程分别采样，不保证同时刻。
4. [内核调用点](evidence/lock-40/irq-calls.log)确认 rtclock_intr 在 timer_intr 之后到达 H 标记，标记函数仅调用 plr_idle_frame。[镜像回读](evidence/lock-40/build.json)记录[合并触控版 2db4aa41181b9b88](out/2db4aa41181b9b88/boot.json)和[默认版 85809cb78657db50](out/85809cb78657db50/boot.json)。保留三卷、同版本 RAM Data、驱动、看门狗时限和原信任缓存。本轮仅做准备，未启动手机。
