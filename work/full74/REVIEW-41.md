# 第 41 轮 · 桌面等什么，心跳为什么也停了

[实发 2db4aa41181b9b88](out/2db4aa41181b9b88/submitted.json) 使用 PLR110、D74AP 22G100、单核及临时 RAM Data。机主看到苹果标志，H 最后也不再变化。[Mac 收到 46,584 字节](out/2db4aa41181b9b88/xnu-usb.json)。**已定位桌面初始化中的同步等待。还没有足以解释 H 停止的内核现场。**

## 先校正时间线

此前按 Mac 收到 `Early boot complete` 的时刻推算超时，混入了启动日志的延迟。第 41 轮，[9 个启动任务的内嵌时间](out/2db4aa41181b9b88/live.log#L1135-L1159)与[相应的内核 exec](out/2db4aa41181b9b88/live.log#L965-L1017)按中位差对齐，最大残差约 0.122 秒。估计早期启动完成于 16:36:07.58，SpringBoard 在 16:36:07.76 执行。Mac 到 16:37:01.81 才收到前一条消息。延迟发生在哪一层尚未确定。

| 轮次 | 早期启动完成文字约晚到 | 估算早期完成至首次拷帧 | 估算早期完成至最后一行 |
|---|---:|---:|---:|
| 37 | 79.6 秒 | 79.1 秒 | 99.0 秒 |
| 38 | 55.7 秒 | 55.0 秒 | 72.1 秒 |
| 40 | 76.4 秒 | 74.8 秒 | 87.0 秒 |
| 41 | 54.2 秒 | 53.7 秒 | 72.3 秒 |

[计算与配对明细](evidence/stall-41/launch-times.txt) · [脚本](evidence/stall-41/launch-times.py) · [未经校正的原始收件间隔](evidence/stall-41/timeline.txt)。这些估计含日志延迟和进程调度时间。最后收件时刻不能精确标定 CPU 停止时刻。T 只是采样线程累计请求的休眠秒数。固件传卷耗时没有参与计算。

[板级时钟](evidence/stall-41/calendar.txt)在没有可用 RTC 时以编译日期减一天作为日历下限。内核版本时间和启动日期符合这一特征。空白卷指向 US/Pacific。按日志初始化前 UTC、之后当地时间换算，原来相差约 8 小时的两条消息实际相隔约 0.72 秒。这与时区切换吻合。第 41 轮 T120 至 T155 的 7 个五秒间隔均在 4.93 至 5.02 秒内。没有据此改动频率、RTC 或超时。最后一次采样之后的时钟和中断状态仍待确认。

## 系统已经走到哪里

1. [三卷已挂载，RAM 偏好回读成功](out/2db4aa41181b9b88/xnu.log#L154-L216)。[第一批启动任务](out/2db4aa41181b9b88/xnu.log#L359-L449)包括 keybagd、usermanagerd 与 launchd 缓存装载。首个 datamigrator 105 退出 0，稍后 213 执行。这些信号都不能证明系统应用、图标和容器已经注册完整。当前 Data 没有 SEP 保护。
2. [首次拷帧和触控驱动接入](out/2db4aa41181b9b88/xnu.log#L510-L525)均有记录。[T145 至 T155](out/2db4aa41181b9b88/xnu.log#L588-L627)，提交、拷贝和退队均为 3，拒绝数为 0。当前参数没有启用额外的软件 vsync 定时器，`vsync=0` 不能说明面板坏了。还没有手指输入或桌面交互证据。
3. [T145 和 T150](out/2db4aa41181b9b88/xnu.log#L588-L622) 的 SpringBoard 26 与 backboardd 60 首线程都在 CoreServices 的 [getServerStoreBlockingWithCompletionHandler:](evidence/stall-41/group-targets.txt#L48-L55) 发出的同步 XPC 请求上等回复。第 40 轮的用户锁未在这次采样中复现。未捕获回复端 PID。
4. [lsd 102 的线程 407 等待 753](out/2db4aa41181b9b88/analysis/wait-result.md)。407 在 [performJournalRecovery](evidence/stall-41/jobcalls.txt#L416-L440) 路径，其后才有相关监听器初始化。753 以无限等待方式等一个任务组清空，组里可以有多个生产者，不能从 `owner=0` 推出锁丢失。[22G100 实际调用点](evidence/stall-41/group-targets.txt)包含应用注册与数据库初始化。
5. 同期线程 415 的 CPU 计数从 11,454,371 增至 50,876,899，切换数从 502 增至 2,398。T150 位于 [MIFileManager 核对路径](evidence/stall-41/surrounding.txt)的 [readlink](out/2db4aa41181b9b88/analysis/preceding-exports.txt) 调用处。符合扫描应用的工作负载，未证明 415 负责 753 正在等的最后一项。正常情况下任务完成后组的代数会增加，等待方得以继续，客户端还需收到数据库回复才会继续这段初始化。
6. [T140 至 T155](out/2db4aa41181b9b88/xnu.log#L569-L628)，PID 1 调用从 30,357 增到 42,736，定时器中断从 35,176 增到 43,112。末次看门狗回调 30/30，USB 轮询 13,805，E0。可用页 312,321，vnode 14,607，目标 66,560。最后的 disk3 xid 124 已完成 120 次事务，flush 369 微秒。没有看到耗尽或未结束的写入证据。

## 两类现象可能怎样关联

**应用扫描迟缓可能延迟服务应答。** [三块 RAM 设备均报 isssd=0](out/2db4aa41181b9b88/xnu.log#L157-L200)。XNU 在优先级冲突时可让低优先级线程睡眠，普通介质的三档周期为 40、85、200 毫秒，固态为 5、15、25 毫秒。没有证据表明每次读取都会等待。[Raphael 实机](https://unixnu.com/devices/raphael-guowenye)也曾记录 lsd 等待 IconServices 及其 I/O 节流。另一个可能的上游依赖是容器服务。预置同版偏好会改变首启迁移路径，[Nuwa 的同版补丁](https://github.com/pubglite55/UniXNU-nuwa/blob/3a90d559b9b390a7382b094af158eec246d3623c/unixnu-patches/0002-make-data-seed-first-boot-migration.patch)说明跳过迁移可能漏建容器。第 37 轮未预置同版偏好也曾停止，因此这次保留原设置，用服务端回执区分。

**单纯等数据库无法解释内核心跳消失。** [H](out/2db4aa41181b9b88/source/device/patches/xnu/plr-idle-timer.patch)在定时器处理返回后绘制，要求控制台可用、已有静止帧且无拷贝占用。USB 收发依赖内核线程。单核下若进入关中断的快照、panic 或硬件等待，两条路径可能同时失去更新。H 的显示条件变化也可能掩盖仍在运行的中断。

- [原版 watchdogd 的服务表](evidence/stall-41/watchdog-path.txt)将 backboardd 配成类型 2，SpringBoard 配成类型 3 并指定 backboardd 为上级。[监控循环](evidence/stall-41/watchdog-loop.txt)先等信号，再查端口、上级返回名单和子项启用位。默认 10 秒一轮、表项 6 轮，不能从打开 IOWatchdog 起给所有进程统一倒数。失联时可能先打印 `marking diagnostic collection next round for …`，下一轮才调用 stackshot。其标志 0x018b200b 包含 THREAD_WAITINFO。[Sirius](https://unixnu.com/zh/devices/sirius-huajifruit)曾在这里遇到开发内核的计数断言，串口没收到 panic。本机仍缺该事件。
- [IOKit 的独立路径](evidence/stall-41/policy.txt)取决于 selector 9 返回值、卷加密迁移状态和实际进入 waitQuiet 的时间。默认等待 60 秒，扩展配置为 120 秒。第 38、40、41 轮的[驱动策略字](evidence/stall-41/comparison.txt)允许请求 panic，尚未确认当轮进入等待。IOKit 超时与用户服务失联都可能走到 panic。
- WDT 的 I 记录软件外设中断进入和返回。原驱动 selector 1 另行更新 daemon 报到计数并计算 90 秒截止时间。两者都不能替代每个用户服务的应答记录。

## 第 42 轮如何判断

本轮唯一的存储策略改动是按 [UniXNU RamBlock](https://github.com/UniXNU/RamBlock/blob/main/NativeRamBlock.cpp) 在[三卷发布](../../src/volumes/Group.cpp)前声明固态介质。已有 I/O 优先级机制、容量上限和校验保持有效。缩短低优先级等待可能增加并发争用。两版均使用原版 `wdt_logging=2`，由 watchdogd 自己向控制台输出 INFO 和 ERROR。新增日志和采样也会消耗少量单核时间。未改变看门狗处置、认证和迁移策略。

| 同一次启动中的证据 | 可以判断什么 |
|---|---|
| `isssd`、`PLR work io_sleeps`、`PLR data` | 核对介质属性是否传到 XNU。[进程节流计数](https://github.com/apple-oss-distributions/xnu/blob/xnu-11417.140.69/bsd/miscfs/specfs/spec_vnops.c#L1807-L1818)表示睡眠次数。结合 Data 的占用和拒绝次数，区分节流与空间不足。 |
| `PLR ipc`、`PLR lswork`、`PLR lsgroup`、`PLR worker` | 先将回复端 PID 与同轮进程对应。仅当等待地址与[实机同版组布局](evidence/stall-41/grouplayout.txt)匹配时报告未完成项和[代数](https://github.com/apple-oss-distributions/libdispatch/blob/main/src/semaphore_internal.h#L37-L84)。代数变更说明曾清空，未完成项不变也可能仍在处理一个长任务。负值或无输出表示未知。 |
| `watchdogd:`、`PLR time`、`PLR quiet`、`PLR registry` | 用实际报到、服务名、等待开始返回值和忙碌设备判断哪条监控路径生效。日历时间与单调计数单列。 |
| H 旁大写 S、小写 s | S 表示已进入快照陷阱调用前，s 表示调用已返回。不能从 S 推断调用者。小写也不代表采集一定成功。 |
| Q、W、P 加八位十六进制数 | Q 表示 IOKit 根等待超时，W 表示看门狗客户端请求 panic，P 记录首次 panic 返回地址相对内核文本基址的偏移。对照[本版代码表](evidence/stall-41/panic-sites.txt)。用于 CPU 心跳的 H 行与下方 PID 1 的 P 计数分开。图层覆盖、无空闲帧或未到记录点都可能看不到标记。 |

[合并触控 a41471c62a9154a0](out/a41471c62a9154a0/boot.json)和[默认 cdea4183fd0e9e6f](out/cdea4183fd0e9e6f/boot.json)均已离线构建。[镜像回读](evidence/stall-41/build.json)确认共用内核、映射完整、missing 和 stubbed 均为 0，启动参数只差触控开关。[调用点](evidence/stall-41/markers.txt)和[采样对象依赖](evidence/stall-41/sample-imports.txt)对应最终内核。早先含调试器专用接口的两份候选已撤下。扩展采样表曾导致 [__DATA 布局失败](evidence/stall-41/expanded-data-layout.log)，复用互斥字段后恢复原 0x17c000 窗口，[原检查通过](out/a41471c62a9154a0/source/layout.json)。未提交第 42 轮，未对手机执行任何操作。
