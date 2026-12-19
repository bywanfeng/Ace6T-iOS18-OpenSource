# PLR110 · UniXNU iOS 18.6.2 真机启动

当前目标为 PLR110 16 GB 临时原生启动 D74AP 22G100 并进入 SpringBoard，在同一轮实机验证显示和触控，能重启回原 ColorOS A 槽且保留用户数据。蜂窝与 Apple ID 分列实测。仅在 RAM 临时引导，无分区刷写、擦除或切槽。

[完整镜像和同轮记录](work/full74/README.md) · [Mac 实时日志](work/full74/Ace6T%20日志.command) · [最近实发编号](work/full74/out/pending) · [默认构建](work/full74/out/staged) · [合并触控候选](work/full74/out/touch-staged)

[第 50 轮候选 82f5e9074fafcfe9](work/full74/READ-50.md) 已暂存，尚未实发。下一次合并测试以底边上滑通过 Hello、画面持续更新并可交互为目标，同时对比电量计与状态栏，记录写屏耗时、息屏请求和 SpringBoard 重启情况。

[第 49 轮实机](work/full74/REVIEW-49.md)确认八核就绪和 A829 缩放。T180 至 T200 每秒只完成约 1.75 帧。第 55 帧后收到内屏关屏请求，之后仍有 68 轮看门狗完整应答。该版没有接入电量计。

[第 46 轮实机](work/full74/REVIEW-46.md)已通过应用扫描并进入 Hello。底部提示 Press Home，实际滑动未推进，最终空闲睡眠触发内核 panic。下一步以真实底边上滑进入语言选择、画面稳定、SpringBoard 持续应答为准，继续向可交互桌面推进。

[第 47 轮候选 b00c267f6d0793b2](work/full74/READ-47.md) 已通过回读，尚未临时引导。

第 34 轮实机已显示苹果标志。[第 36 轮](work/full74/REVIEW-36.md)确认 backboardd 终止首个 SpringBoard。[第 37 轮](work/full74/REVIEW-37.md)的 keybagd 正常退出，实机首次出现进度条。[第 38 轮 3fba19ab47340b18](work/full74/REVIEW-38.md)写入同版本空白 RAM Data 偏好，三帧均退队，机主看到苹果标志，无进度条和文字。末条日志在首帧后 17.033 秒。桌面、本轮回到 ColorOS 的结果、触控、蜂窝及 Apple ID 均未确认。开发环境没有 SEP 硬件保护，不能用于真实账号或敏感资料。

[第 39 轮合并触控版 b3139bbcf57788af](work/full74/REVIEW-39.md)已实发。两张现场照片和 13 帧符号化结果确认自研软件看门狗的 WD1 到期，触发内核 panic。未看到苹果标志。主机没有收到首帧完成或实际触控启动回执。未确认本轮恢复结果。

[第 40 轮合并触控版 0c702d3ca96ce41f](work/full74/REVIEW-40.md)已实发。三卷通过，苹果标志与 T170 停留。三帧退队，33 次看门狗中断均返回，S3910 已被 IOHIDEventDriver 打开。SpringBoard 首线程在 CoreServices 内等待，未确认持锁线程、全机停顿原因、桌面交互和恢复结果。

[第 41 轮合并触控版 2db4aa41181b9b88](work/full74/REVIEW-41.md)已实发。SpringBoard 和 backboardd 等待 LaunchServices 数据库。lsd 正在恢复通知日志并等待任务组，另一个工作线程仍有活动。最后采样 T155，机主确认 H 也停止更新。未证实内核停顿的触发方。

[第 42 轮合并触控版 a41471c62a9154a0](work/full74/REVIEW-42.md) 三卷挂载，固态介质声明已生效。实机栈确认 PID 51 watchdogd 在等待 IOKit 归静时超时，触发内核 panic。采样中 defaults 持续忙的最强线索为 AppleImage4 缺少 IOAESAccelerator 服务。未确认恢复。

[第 43 轮](work/full74/REVIEW-43.md)已通过三卷校验和 IOKit 归静。watchdogd 因用户服务失联请求 panic。backboardd 首次退出栈命中 QuartzCore 轮询 IOAcceleratorES，至 T300 零帧。第 44 轮[合并触控候选 b8145b2954e53478](work/full74/READ-44.md)已[回读](work/full74/evidence/merge-44/build.json)。沿用 IOAcceleratorES 适配，加入首报 USB 直发、服务追踪和滚屏优化。保留原看门狗、温控和启动参数。旧候选 cd551a1ab6777032 留档。b8145b2954e53478 已临时引导，发送与 Booting 均返回 OKAY。[实机记录](work/full74/out/b8145b2954e53478/live.log)单独保存。

[第 44 轮离线演练](work/full74/evidence/rehearsal-44/README.md)已在合成硬件上执行候选 XNU，挂载三卷并在 PID 1 之前枚举到一个 IOAcceleratorES。共享缓存映射成功，launchd 启动后出现 SpringBoard PID 27、watchdogd 和 thermalmonitord 的执行记录。模拟和历史串口回放单独留档。真机桌面与交互仍未确认。

[第 44 轮实机](work/full74/REVIEW-44.md)确认 IOAcceleratorES 匹配，backboardd、thermalmonitord、CommCenter、audiomxd 恢复应答。完成 7 帧并接入 S3910 事件驱动。SpringBoard 15 次以 SIGABRT 退出，首栈到 __cxa_throw，监控开启 190 秒后看门狗触发 panic。仍缺异常调用者和正文，桌面、触控交互与本轮恢复状态未确认。

## 完整镜像实测

[第二十轮 C36213276A89BFEF](work/full74/out/c36213276a89bfef/live.log)取到同轮 USB0 映射 1 → 2 → 1、FAT、DarwinBoot、视频参数、4 GiB 窗口和三卷分配记录。[手机实收 32,747,537 字节](work/full74/out/c36213276a89bfef/analysis.json)。第 33 次请求在电脑读文件时失败。已分开卷与进度文件的变量并改用 Mu CopyMem。[电脑全段读取回归](work/full74/evidence/usb-c362/host-plan.log)覆盖 8,262 块及 260 次进度写入，使用模拟请求，不能计入实机收卷。ColorOS A 槽、五项摘要与解锁已确认。

[第二十一轮 D78447AB8DE91B64](work/full74/REVIEW-113952.md)首次收到全部 38 段、8,262 块的实机 [PLR18END 回执](work/full74/out/d78447ab8de91b64/transfer-summary.json)。11:39:52 同轮画面确认最终内存图已接受，开始执行 ExitBootServices 回调。仍未证实回调返回、正式 XNU 接管、三卷挂载和 SpringBoard。手动重启回原 A 槽，五项摘要未变，CE 解锁，无线调试已连。

[第二十二轮 8B9E20E00C4E3B1A](work/full74/REVIEW-121122.md) 已实机进入正式 XNU，显示内核文字，发布三个块设备并挂载 OS。因挂载后验证根卷失败在 bsd_init.c 第 946 行 panic。已手动重启回 A 槽、核对五项摘要、解锁并恢复无线调试。下一轮合并本地签名卷验证、挂载回执及圆角留白，目标仍为 SpringBoard。

[第二十三轮 1E6A7BE98B791344](work/full74/REVIEW-122817.md) 首次实机确认 OS、SystemOS、Data 三卷挂载和 PID 1 进入 Darwin Ignition。根卷通过本地所有者签名验证，Apple APFS 认证结果仍为 80。AMFI 在 ConfigurationSettings.cpp 第 360 行因 No PMGR 停止。已恢复原 A 槽、五项摘要一致、用户存储已解锁，无线 ADB 已恢复。下一步接入板级 PMGR 服务，仍以实机进入 SpringBoard 为准。

[第二十四轮 4CA448904667CC01](work/full74/REVIEW-124725.md) 三卷传输校验通过。PMGR 启动时本地读回调用发生 PAC 异常，本轮未到挂载。已用实发内核对齐调用点和虚函数表。ColorOS A 槽与五项分区摘要已确认。此轮与上一轮分别记录。

[第二十五轮 3DB8C15FD4A69F84](work/full74/REVIEW-130444.md) PMGR 读回 4，AMFI 已读取。三卷挂载后 PID 1 到达 Darwin Ignition。显示注册失败，触控未取得 SPI，未见用户服务执行结果。第 26 轮候选改用已挂载 SystemOS 的共享缓存并记录映射及服务启动情况。

[第二十六轮 11BFA819E34E431B](work/full74/REVIEW-173749.md) 共享缓存映射返回 0，随后 PID 1 收到 SIGBUS，启动失败。已核对 A 槽、五项摘要和解锁。下一轮记录首次用户访问异常，修复保存 panic 时的二次崩溃。

[第二十七轮 1D67B8F6D3CB8D4C](work/full74/REVIEW-180000.md) 取得 PID 1 首次异常及栈快照。dyld 分页器对合法的 launchd 页面返回 4，已改为按镜像内偏移拼页，等待实机验证。

[第二十八轮 52F367D696F0D7E7](work/full74/REVIEW-182327.md) 实机 launchd 已启动 PID 2 fsck，后者发生用户态访问异常。正在验证 Swift 指针地址宽度。

[第二十九轮 EDE87AFCAA69BC98](work/full74/REVIEW-184139.md) 照片记录 PID 27 成功换入 SpringBoard。PID 67 xpcproxy 启动服务时因内存记账标签为空触发内核断言。第 30 轮修正分离布局下扩展代码的识别范围，记录锁页时的标签和目标文件名。尚未观察到桌面。

[第三十轮 501D5638434915BD](work/full74/REVIEW-065801.md) 已越过锁页断言，PID 193 SpringBoard 先退出，随后 PID 199 watchdogd 的 SIGTRAP 触发内核 panic。断点与查不到 IOWatchdog 服务的路径吻合。下一轮接入原生策略和板端软件定时器，单独保留桌面进程的崩溃栈并放大文字。

[第三十一轮 8A377E79ADF848FF](work/full74/REVIEW-075240.md) 已实发。watchdogd 找到服务后在 IOServiceOpen 失败路径触发 SIGTRAP，最终触发内核 panic。显示器成功打开 4 次，没有收到换帧请求。三卷校验通过，XNU 因 USB0 的 SID 已占用而拒绝接管，Mac 未收到内核日志。未确认桌面或重启结果。

[第三十二轮 8A22F102E98E3BE1](work/full74/REVIEW-081645.md) 已实发。内核和用户态均记录 watchdogd 打开匹配服务时被拒，最终 PID 133 退出触发 panic。USB0 的 DMA 域已建立，Mac 给新设备分配地址失败。串口实收 0 字节，显示换帧 0 次。尚未确认桌面或重启结果。

[第三十三轮 5CD9948E26757565](work/full74/REVIEW-33.md) 三卷通过校验，Mac 收到 36,134 字节 XNU 日志。首核注册前已执行看门狗初始化，服务查找失败，权限尚未测试。PID 26 执行 SpringBoard，换帧为 0，触控未获得 SPI 总线。PID 152 watchdogd 退出触发 panic。

[第三十四轮 D9B314E040DF5F5D](work/full74/REVIEW-34.md) 用户观察到苹果标志。看门狗服务打开成功，显示完成两帧。SpringBoard PID 26 收到 SIGKILL，PID 207 随后启动，临时 Data 盘报告写入空间不足。尚未确认桌面。

[第三十五轮 4045AA59611FB99E](work/full74/REVIEW-35.md) 实机确认 Data 写入上限 1 GiB，watchdogd 打开成功，显示完成三帧。SpringBoard PID 26 被终止，内核记录 context=60/backboardd、ns=0、code=0，随后 PID 205 重新执行。+160 秒后日志中断，USB 控制请求超时，随后恢复 Android ADB。尚未确认终止原因和桌面。

[第十八轮 F53D63A3AD76F907](work/full74/out/f53d63a3ad76f907/live.log)首次完成 UniXNU USB 枚举，Mac 在提交后 13.222 秒识别出 1209:0001。此前第十五至十七轮的地址分配超时已越过。电脑端 libusb 句柄管理异常导致未完成握手，已修正。A 槽恢复、五项摘要和解锁均已确认。各轮的[双端记录和改动](work/full74/README.md)单独保存。

[第十四轮 DD6FF5789613DDD3](work/full74/out/dd6ff5789613ddd3/panel.json)在 DWC3 停机状态下准备发出首笔 EP0 OUT STARTTRANSFER，最后可见的是写入前的记录。未见传卷端点或读卷请求。[本轮恢复记录](work/full74/out/dd6ff5789613ddd3/roundtrip-20261217-095152.json)确认原 A 槽、五项摘要、CE 与解锁。此前同镜像的低电量检查未发送镜像。后继 D734 已采用社区 0114 的启动顺序。

[08:15:42 实机复盘及下一轮读数说明](work/full74/REVIEW-081542.md)

[第十三轮 9cd9573a5ca57526](work/full74/out/9cd9573a5ca57526/panel.json)确认补全原厂 SCM 接口后 Mailbox 14 消失。EP0 两个环的上下文分配已返回，未见第一次 USB 事件返回，零读卷，随后主机见高通 900E。[恢复日志](work/full74/out/9cd9573a5ca57526/live.log)记录原 ColorOS A 槽、五项摘要相同及用户解锁。三卷传输、正式内核、SpringBoard、显示与触控仍待同轮验证。蜂窝和 Apple ID 均未实测。

[第七轮 7860f55097a860ed](work/full74/out/7860f55097a860ed/panel.json)进入 USB 枚举等待，主机未看到本轮传卷端点，读卷请求 0。[实机恢复](work/full74/out/7860f55097a860ed/live.log)确认 ColorOS A 槽、启动编号改变、五项摘要一致及用户解锁。

[第八轮](work/full74/out/8fefde54bdf8fc2e/panel.json)确认 QUP 锁名报错消失，[第九轮](work/full74/out/a261b6fedf4ad036/panel.json)仍未观察到首次 USB 连接事件返回。两轮均已回到原 ColorOS A 槽并复核五项摘要和用户解锁。

[第十轮](work/full74/out/4661e88d5db09cc0/panel.json)使用高通 USB 2.0 Start 接口，首次 HandleEvent 进入 UsbfnDwc3Dxe+0xA84C 共用硬件等待。首次采样为 10 µs，无法由此确定最后等待的是控制器复位还是端点指令。主机没有收到传卷请求。[恢复记录](work/full74/out/4661e88d5db09cc0/live.log)确认原 A 槽、五项摘要、CE 和解锁。

## 历史阶段 · XNU 真机入口验收

目标是在一加 Ace 6T PLR110 16 GB 上，经 Mu 和 UniXNU 进入 iOS 18.6.2（22G100）对应的 XNU。只临时加载，保留原始分区和用户数据。全程使用 libusb 连接 ADB，fastboot 仅作查询、临时引导和返回原系统。禁止刷写、擦除或切换活动槽。

**早期 MMU 阶段已于 2026-12-17 04:21 JST 核实。** [22G100 诊断 XNU 开启 MMU，进入 arm_init 后返回 ColorOS](work/mu-mmu/README.md)。下一步核对 4 GiB 内核窗口和三卷在同一轮的内存分配、释放与返回。

**前一阶段已于 2026-12-17 04:04 JST 通过。** PLR110 真机运行到 XNU 首核建表完成的位置，随后返回原系统。入口、交接和解锁复查见[验收摘要](work/mu-xnu/out/54d9b76ab7803a21/accepted.json)和[过程说明](work/mu-xnu/README.md)。该轮止于 MMU 启用之前。

| 要回答的问题 | 同轮需要的证据 |
|---|---|
| 内核这次独占哪一段内存 | 原厂引导器加载的 ARM64 Image 内 `[0xa8804000, 0xae804000)` 共 96 MiB。现场 FDT 覆盖并排除保留区、initrd 和返回程序。Mu 只读检查实际页表，最终 EFI 内存图有且仅有一个非运行时保留描述符覆盖内核。内存图封存后不再分派驱动。 |
| 实际执行到了哪里 | [UniXNU 诊断内核](port-entry/device/patches/xnu/plr-image-return.patch)从 `__start` 进入首核初始化并建立两套页表。XNU 自己填写入口、完成位置、页表根、时间戳和本轮随机数绑定值，返回端核对整个页表池。只接受实机取得的 512 字节原始回执。 |
| 是否回到原来的系统 | 同一 USB 设备，启动编号已变，ColorOS C.11 A 槽完成开机，boot_a、init_boot_a、vendor_boot_a、abl_a、efisp 的 SHA-256 与启动前逐项一致。解锁后在同一启动编号下再读相同回执并确认文件加密和用户 CE 状态。 |

[诊断包细节](work/mu-xnu/README.md)说明了内存边界、复用的社区代码与证据范围。此处的独占由 ARM64 直接启动契约、现场内存图和只执行预定指令的交接路径共同限定，未逐个测量 SoC 外设 DMA。接受这项结果不代表可以占用高位内存。后续仍有地址转换、三卷、显示触控、SpringBoard、蜂窝及 Apple ID 各自的验证。

上一次实机结果属于不同的镜像。2026-12-17 03:33 JST [Mu 临时启动](work/mu-pass/out/56af9709f4047f63/roundtrip-20261217-033313.json)读到 [DXE 阶段 6](work/mu-pass/out/56af9709f4047f63/device.json)，高位候选 12.5 GiB，实际授权、映射和发布均为零。已返回 A 槽，五项摘要一致，并已[解锁复核](work/mu-pass/out/56af9709f4047f63/unlocked.json)。

[第 48 轮候选 e51b760fd43c93ab 与虚拟演练](work/full74/READ-48.md)将同一轮启动中的核心中断增量、A829 完成帧、写屏速度、显示控制器计数和 Hello 上滑结果放在一起判读。当前为电脑离线阶段。等用户明确指定本轮引导后才进行手机临时启动。

[第 48 轮复盘](work/full74/REVIEW-48.md)确认多核初始化误判导致看门狗服务未注册。第 49 轮 09406ad70f746669 保留八核并采用原生调度器就绪检查。首要验收是 WDT 成功打开、首帧出现和 Hello 上滑。当前仅完成离线验证。
