# 一加 Ace 6T · UniXNU 完整临时启动

[第 50 轮候选 82f5e9074fafcfe9](READ-50.md) 已[回读](evidence/display-50/build.json)，尚未实发。合入电量计读取、像素窗口写合并、RAM 内的保持亮屏偏好和拒帧记录。下一轮需核对真实电量、画面更新和上滑响应。

最近实发为[第 49 轮 dfa2b4aabce4be5a](out/dfa2b4aabce4be5a/live.log)。[实机复盘](REVIEW-49.md)记录八核、看门狗、GPU 缩放及第 55 帧停更。画面停止后服务仍有应答。

本目录面向 PLR110 16 GB，目标为 D74AP iOS 18.6.2（22G100）的 SpringBoard。正式内核位于 [port-full74](../../port-full74)。本目录的镜像装入 Mu、内存 FAT、DarwinBoot 与正式内核，三卷由 Mac 端按固件请求提供，共 8,659,980,407 字节。没有接到正确的 USB 请求，不能认定已经开始传输系统卷。

此前成功到达 Hello 的[第 46 轮合并触控版](out/a6a9f60bcdbb07eb/submitted.json)，[实机日志](out/a6a9f60bcdbb07eb/live.log)与[摘要](out/a6a9f60bcdbb07eb/boot-summary.txt)独立于离线演练。第 42 轮的[照片与栈复盘](REVIEW-42.md)确认 watchdogd 等 IOKit 超时触发内核 panic。

[第 44 轮离线演练](evidence/rehearsal-44/README.md)区分候选镜像执行、模拟硬件和旧日志回放。正式采集器已接入[故障摘要、首报和每次收件的索引](READ-44.md#mac-端故障记录)。

## 第 48 轮多核与显示

[第 48 轮实发版 e51b760fd43c93ab](READ-48.md) 在 6E+2P、软件 IPI、A829 缩放和触控合并版上增加 5184 字节行距读取与只读显示计数。[原 48 版](out/f6bf66bcc971f181/boot.img) 和第 47 轮单核回退版都保留。第 48 轮在首帧之前触发了内核 panic。

## 第 47 轮合并触控候选

[b00c267f6d0793b2](READ-47.md) 已通过镜像回读，补齐全面屏设备树并暂缓整机睡眠。合并显示缓存读取、触控事件队列记录和多次 SpringBoard 中止栈。尚未上机。

## 第 46 轮合并触控版

[应用扫描修复 a6a9f60bcdbb07eb](READ-46.md)已在[第 46 轮真机](REVIEW-46.md)通过。可见 Hello 及 Press Home，触控上滑未推进。SpringBoard 首次中止时扩展的容器标识为空。最终在空闲睡眠入口触发内核 panic。

## 第 45 轮合并触控版

[第 45 轮复盘](REVIEW-45.md)确认首个 SpringBoard 进程加载应用时 _systemAppInfo 为空，触发 NSInvalidArgumentException。看门狗随后因未收到报到请求 panic。

[2b3711a0a244a242](out/2b3711a0a244a242/submitted.json) 已提交临时引导，fastboot 返回 OKAY。[镜像回读](evidence/merge-45/build.json)与[日志格式验证](evidence/merge-45/parser.txt)通过。首个 SpringBoard SIGABRT 最多记录 32 帧，按 PID 和序号判读 SBpc。SBnote 读取可用的崩溃摘要。SBwi 仅保留首次 CA 客户端成功与首次 CREATE2 失败，需对齐同一 PID。保留原权限、看门狗、温控与三卷。实机结论以[本轮日志](out/2b3711a0a244a242/live.log)为准。

## 第 44 轮实机

[第 44 轮复盘](REVIEW-44.md)确认 backboardd 等服务恢复应答，显示提交和退队均为 7 帧。SpringBoard 15 次以 SIGABRT 退出。USB 已收到点名 SpringBoard 的首报和首个异常退出栈。

## 第 43 轮合并触控版

[第 43 轮实机复盘](REVIEW-43.md)确认三卷通过、IOKit 归静。watchdogd 在多项用户服务失联后请求 panic。backboardd 首次退出时正轮询 IOAcceleratorES，桌面未出现。第 44 轮[合并触控候选 b8145b2954e53478](READ-44.md)已[回读](evidence/merge-44/build.json)。沿用 IOAcceleratorES 适配，加入首报 USB 直发、服务追踪和滚屏优化。保留原看门狗、温控和启动参数。旧候选 cd551a1ab6777032 留档。两版均未上机，等待明确引导指令。

## 第 42 轮实机记录

[合并触控版 a41471c62a9154a0](out/a41471c62a9154a0/boot.json)和[默认版 cdea4183fd0e9e6f](out/cdea4183fd0e9e6f/boot.json)共用一份正式内核。[镜像回读](evidence/stall-41/build.json)确认两版都启用原版 watchdogd 的 INFO 及 ERROR 日志，启动参数只差 `plr-spi4=1`。仅触控版已引导，[整卷校验通过](out/a41471c62a9154a0/worker-once.log)。三盘均为固态，T170 仍为零帧，未确认触控和恢复。

第 42 轮[调用点](evidence/stall-41/panic-sites.txt)与[第 43 轮](evidence/quiet-42/panic-sites-43.txt)不同，请按实际引导的内核判读。

## 第 41 轮实机记录

[2db4aa41181b9b88](out/2db4aa41181b9b88/submitted.json) 的[等待栈](out/2db4aa41181b9b88/analysis/wait-result.md)已用 D74AP 22G100 缓存核对。[校时结果](evidence/stall-41/launch-times.txt)显示早期启动完成的日志延迟约 54 秒才传到 Mac。不可直接从这条消息的接收时刻推算系统超时。

## 第 40 轮实机记录

[合并触控版 0c702d3ca96ce41f](out/0c702d3ca96ce41f/boot.json)已[临时引导](out/0c702d3ca96ce41f/submitted.json)，[默认版 6783c3daba588700](out/6783c3daba588700/boot.json)未提交。[第 40 轮回读](evidence/panic-39/build.json)及[看门狗修复](REVIEW-39.md)保留。第 40 轮实机越过第 39 轮的首帧前故障点，看到三次退队和触控驱动接入。[首帧后两次采样](out/0c702d3ca96ce41f/analysis/wait-window.json)均在 SpringBoard 内部的 CoreServices 用户锁上等待。持锁线程号尚未知。

## 第 39 轮实机记录

[默认版 76a72b005ae9e0bf](out/76a72b005ae9e0bf/boot.json) 和 [触控版 b3139bbcf57788af](out/b3139bbcf57788af/boot.json) 共享一份内核。[原始构建回读](evidence/stall-38/build.json)确认内核、配置、信任缓存与三卷参数。触控版已于 14:50 JST [临时引导一次](out/b3139bbcf57788af/worker-once.log#L2)，默认版未提交。二者均含第 39 轮计时缺陷，保留供历史对照。

两版修正 2656 像素文字区判断，将 vnode 目标改为 66,560，并在首帧附近观察桌面服务等待位置、文件缓存、刷新及电源状态。屏幕 G 是硬件定时器中断计数，W 和 I 仍是软件看门狗计数。USB 断流后若见 T 和 G 继续变化，可确认内核仍在调度。进入 CPU 休眠路径时尝试单独写出 CPU SLEEP。详见[首帧时序和判据](REVIEW-38.md#下一次真机如何判读)。

## 第 38 轮合并候选

[3fba19ab47340b18](out/3fba19ab47340b18/boot.json) 已于 13:59 JST [临时引导一次](out/3fba19ab47340b18/submitted.json)。[发送和 Booting 均为 OKAY](out/3fba19ab47340b18/worker-once.log#L2)。本轮未启用 SPI4。[同版本 Data 偏好写入成功](out/3fba19ab47340b18/live.log#L811)，未收到迁移插件包装进程的执行记录，未确认完成迁移。[从镜像内核读回的配置](evidence/firstboot-38/build.json)为 D74AP 22G100，missing=0，stubbed=0，信任缓存未变。

- 根据[社区实测和已知代价](REVIEW-37.md#社区的结果如何影响下一轮)，用 [plr-same-build=1](out/3fba19ab47340b18/source/device/patches/xnu/plr-same-build.patch) 在已验证的本次空白 RAM Data 中以独占创建方式新增 com.apple.migration.plist，使用当前系统版本 22G100。保留已有文件和待迁移标记，创建失败时打印错误并让原系统决定迁移。构建时从 board.toml 去掉该参数即可恢复第 37 轮的首次迁移行为。三卷来源、1 GiB 临时写入上限、设置向导、看门狗和服务策略未变。无真实 SEP，不能用于账号或个人数据。
- 实机先看 `PLR Data seed=22G100 rc=0`，它只表示本轮 RAM 偏好写入、内容读回、设置属主与关闭成功。再看迁移包装进程、Setup、SpringBoard 的执行与退出以及实际画面。若出现欢迎页，单独记为进入设置向导。未验证图标、程序容器、响应输入及桌面时不得记为通过。
- [状态行](out/3fba19ab47340b18/source/device/patches/xnu/plr-frame-progress.patch)在 T120 至 T300 期间使用原有采样线程。F 为累计完成拷帧，B 为采样时是否正在拷贝，R 为原显示队列退队数。USB 串口另带 S 成功提交数和 X 失败数。其他字段沿用第 36 轮定义。本轮守卫只接受 2800 像素高的文字区，挡住了实际 2656 像素区域的状态行。最后一条 USB 心跳为 T155。
- [缩放器](out/3fba19ab47340b18/source/device/package/PlrDisplay.hpp)改为编译时生成列索引。[逐像素对照](evidence/firstboot-38/pixels.log)覆盖两种分辨率，[ARM64 反汇编](evidence/firstboot-38/render.txt#L100-L114)显示内层按表取列。实机性能待测。

## 合并触控候选

[touch-staged](out/touch-staged) 对应合并触控版，[staged](out/staged) 对应默认版，[pending](out/pending) 只跟随实际提交。旧版 [d2d175d815c935a3](out/d2d175d815c935a3/boot.json) 及[旧版镜像记录](evidence/spi4/build.json)留作触控实现来源。

- 第 37 轮[没有获得 SPI](out/7e8f9e773b703e3a/xnu.log#L223)。按[同机供电和复位](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/blob/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c/board/package/Ace6tPhysicalTouch.cpp)和 [SE DMA](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/blob/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c/board/package/Ace6tTouchDma.cpp#L257-L321) 适配[本机资源提供者](out/d2d175d815c935a3/source/device/package/PlrTouchBoard.cpp)。只有平台未提供接口时才使用。首帧拷贝成功后由触控线程启动硬件，启动主路径不等触屏就绪。
- [地址翻译](out/d2d175d815c935a3/source/device/package/PlrSpiDomain.c)复用 USB 调试驱动的 SMMU 实现，沿用已初始化的寄存器窗口。触控用独立 SID 0xa3 和页表。[主机页表测试](evidence/spi4/tables.log)只覆盖两个 4 KiB 缓冲区，发送页只读，接收页可读写，均不可执行。实机供电、DMA 和 USB 共存仍待测。
- 22G100 内嵌的通用触控匹配项带有 `IOMatchDefer`。[Trogdor k46](https://github.com/chiba233/Trogdor-ipadOS/blob/dc4041a8c0d3f411eb39ae9a38971764322c4bbd/docs/hardware-tests.md#L1175-L1218) 记录过硬件报告成功却没有事件接收方的情形。按[其匹配逻辑](https://github.com/chiba233/Trogdor-ipadOS/blob/dc4041a8c0d3f411eb39ae9a38971764322c4bbd/platform/coachz-prelink/package/CoachzHid.cpp#L50-L105)，[触控线程](out/d2d175d815c935a3/source/device/package/PlrTouchTransport.cpp)在控制器应答后为 PlrTouchDevice 下的 SPI 触屏单独注册 IOHIDEventDriver，限定用途页 13、用途 4。[HID 适配器](out/d2d175d815c935a3/source/hid-path/PlrTouchDevice.cpp)把触屏属性发布到匹配的接口和事件服务。保留原通用项，无模拟按键或手势。

同轮先看 `PLR Data seed=22G100 rc=0`、迁移进程、F/B/R 以及实际界面。以下日志按层次判断触控进度。

| 日志 | 可确认的范围 |
| --- | --- |
| `SPI4 board grant=0`，`rails … rc=0`，`domain rc=0` | 依次接受板级资源、供电函数成功、建立 DMA 映射 |
| `S3910 start=0`，`HID match added=1`，`HID started` | 控制器应答，匹配规则提交，设备服务启动 |
| `IOHIDEventDriver integrated` | 已找到本触屏的事件驱动并设置内建屏幕属性 |
| `first sensor contacts=…` | 收到第一次真实非空触点 |
| `first HID report contacts=…` 或 `first HID reject=…` | 记录单指、多指、抬起各自首次成功提交，或首次失败码。界面反应需机主确认 |

验收需要看到 SpringBoard 主屏幕，手指滑动和点按引起预期界面变化，并在本轮结束后回到原 ColorOS A 槽、用户数据保留。只有设置向导或只有接收日志时分开记录，不算桌面通过。

## 第 37 轮实机记录

[7e8f9e773b703e3a](out/7e8f9e773b703e3a/boot.json) 已临时引导一次，[三卷校验通过](out/7e8f9e773b703e3a/transfer-summary.json)。[镜像内核检查](evidence/firstboot-37/build.json)确认与内核集合摘要一致，missing=0，stubbed=0，原信任缓存未变。[组件测试](evidence/firstboot-37/component.log)在 Mac 上完成。

- [密钥服务](out/7e8f9e773b703e3a/source/device/package/PlrRamState.cpp)使用 [UniXNU AppleKeyStoreState 309cf58](https://github.com/UniXNU/AppleKeyStoreState/blob/309cf58559f4671cc8541c9375440801a698c671/README.md) 和 [Nuwa](https://github.com/pubglite55/UniXNU-nuwa/blob/a-track-ios18/package/KeyStoreProbe.cpp) 的延后注册方式。[启动入口](out/7e8f9e773b703e3a/source/device/patches/xnu/plr-ram-start.patch)在原有三卷校验后、首次执行 launchd 之前。仅用于当前已锁定摘要的全新 RAM Data。如有现成系统密钥包、临时写入文件或已有同名服务，拒绝替代。软件状态对应无密码的临时测试环境，包装材料由 XNU 本次启动生成，不使用硬件身份或 Android 密钥。没有 SEP 硬件保护，不能用于保存真实账户、密码或个人资料。
- [平台标识](../../port-full74/build.py)使用本地构建时随机数配合 D74AP 的芯片类型，供 XNU 生成 IOPlatformUUID。不同镜像之间不继承。保留原始 Data 模板和首次启动迁移，不预写完成标志。记下 PreBoard、Setup、lsd、keybagd 和迁移程序的完整进程名与退出结果。此次没有把被 Data 覆盖的可选系统应用复制进 1 GiB 临时层，应用注册仍待观察。
- [启动期电源管理](out/7e8f9e773b703e3a/source/device/package/PlrVolumeProvider.cpp)使用 IOKit 的 CPU 和防空闲休眠请求，在 T120 申请，采样线程运行到 T300 时释放。没有全局禁睡，保留低电量、过热和看门狗处理。没有证据证明第 36 轮确实入睡。若首个 SpringBoard 存活且帧号在 1 至 3 之间保持 15 秒，屏幕也会尝试显示计数。

[最后 14 行](out/7e8f9e773b703e3a/xnu.log#L553-L566)确认 T165 至 T180 间 PID 1、看门狗和 USB 都还在推进，未记录到 SpringBoard 被杀。F0 也可能表示正在绘制。详见[本轮时间线及社区对照](REVIEW-37.md)。

## 第 36 轮实机记录

[12a4650792684d10](out/12a4650792684d10/boot.json) 已临时引导一次，[三卷校验通过](out/12a4650792684d10/transfer-summary.json)。内核集合 missing=0、stubbed=0。保留上一轮三卷、内存和看门狗策略。

- [发送方记录和单行状态](out/12a4650792684d10/source/device/patches/xnu/plr-stall-progress.patch)用于区分 [第 35 轮的两条候选调用路径](REVIEW-35.md#下一轮要区分的调用)。直接向 SpringBoard 发 SIGKILL 的单目标 kill 系统调用通过原权限检查并释放目标引用后，才采集发送者 PC、LR 和最多 8 个栈地址。其他路径仍有原有上下文记录。
- [原有计数线程](out/12a4650792684d10/source/device/package/PlrVolumeProvider.cpp#L135)在 +120 到 +240 秒之间每 5 秒采样，之后每 20 秒至 +300 秒。USB 状态为 2 时输出 `PLR progress`。单核下有已完成帧、连续两次采样帧号相同，且出现 SpringBoard 的 SIGKILL 或 USB 状态 3 时，尝试在屏幕下方画一行。正在换帧或进入重启界面时让出显示。
- T 为采样线程累计计划秒数，P 为 PID 1 调用计数，F 为完成帧号（0 也可能正在绘制），K 为观察到的 SpringBoard SIGKILL 次数，W 为看门狗计时回调次数，I 为中断进入数和返回数，U 为 USB 线程状态和成功轮询数，E 为设备端错误号。
- 串口沉默时，若 T、W 仍增长，说明这些线程仍能被调度。U3 表示 USB 线程退出，U2 后的轮询数增长只能证明本机轮询完成。若 T 到 300 后停止，属于预期结束。仅凭静止画面不能判断整机停机。

## 首次显示苹果标志后的实机记录

[第 34 轮实发镜像 d9b314e040df5f5d](out/d9b314e040df5f5d/boot.json)保留为首次看到苹果标志的版本。[新旧镜像调用位置](out/5cd9948e26757565/analysis/watchdog-order.json)确认看门狗改在根卷验证后、PID 1 启动前初始化。

[第 35 轮 4045aa59611fb99e](out/4045aa59611fb99e/boot.json)已临时引导一次，[fastboot 发送和 Booting 均返回 OKAY](out/4045aa59611fb99e/worker-once.log#L2)。临时 Data 按需增长至 1 GiB，保留 SpringBoard SIGKILL 原因记录。[第 34 轮实机照片](out/d9b314e040df5f5d/analysis/apple-logo.jpg)已和原始日志一起存档。

## 看日志

双击 [Ace6T 日志.command](Ace6T%20日志.command) 可实时查看。窗口跟随 [当前编号](out/pending) 切换，关闭窗口不影响引导。命令行可用 `python3 -B bootlog.py --once` 查看当前记录。每轮记录都在 `out/<BOOT ID>/`。

- `live.log` 按本机时钟汇总。HOST 是电脑观测结果，PHOTO 是用户提供的屏幕照片，DXE 与 MU 是 USB 传回的固件记录，MEDIA 是按需传输进度。
- `roundtrip-*.json` 记录临时引导和传输事件。启动命令 OKAY 仅代表引导器接受了镜像。
- `dxe.jsonl`、`firmware.log`、`progress.jsonl` 在实际收到相应事件后才出现。固件和收卷共用一个 USB 连接，日志查看器无需接管 USB。
- 在 USB 建链之前，串口日志先写到本轮私有 RAM。连接成功后补传。特定早期构造失败可以随原厂启动的私有设备树带回末尾 32 KiB。普通冷复位会丢失尚未上传的 RAM 记录。此时可用 `python3 -B photo.py IMG_YYYYMMDD_HHMMSS` 拉取用户指定的红米相机照片，不遍历相册。照片有 BOOT ID 时按编号核对。
- 从第 31 轮起，完整收卷后后台任务自动查找 PLR110XNU 串口。`xnu-usb.json` 记录连接情况，`xnu.log` 保存原始串口数据，`live.log` 中的 XNU 行用于实时查看。若未收到内核输出，单凭 PLR18END 不能判断 XNU 是否启动。
- `host-replay/` 是电脑上的仿真，不能作为实机记录。

## 实机记录

| BOOT ID | 观察到的最远位置 | 恢复 |
|---|---|---|
| [8a731a740a2b95b7](out/8a731a740a2b95b7/panel.json) | EnvDxeEnhanced 构造阶段缺少调度器接口 | 已回 A 槽 |
| [0ceda4a4c82b2a46](out/0ceda4a4c82b2a46/live.log) | [红米照片](out/0ceda4a4c82b2a46/panel.json) 显示 Mailbox 查 DT 失败，QcomScmiDxe 取指异常。按时刻对应，无屏显轮次码 | A 槽、五项摘要及解锁确认 |
| [92cad1d1d8ff6f48](out/92cad1d1d8ff6f48/live.log) | [同轮照片](out/92cad1d1d8ff6f48/panel.json) 显示 OplusProject+0x1d58 读 0x8。该固件依赖实体文件系统，下一轮从两个装载清单中移除 | A 槽、五项摘要及解锁确认 |
| [fd702f9a87363f71](out/fd702f9a87363f71/live.log) | [照片按时间对应](out/fd702f9a87363f71/panel.json)。FvUtilsDxe 在 AutoGen.c 第 565 行断言，0x1504 调用 0x8520 查不到 gEfiFvListHobGuid。去掉无使用方的厂商 FV 扩展，继续使用 DXE Core 的 FV2 | A 槽、五项摘要及解锁确认 |
| [7860f55097a860ed](out/7860f55097a860ed/live.log) | [照片同号](out/7860f55097a860ed/panel.json)。USB STEP 23 已执行 StartEx 并取得两块低位 DMA 缓冲。主机见 05c6:900e，未见 1209:0001，零读卷请求 | A 槽、五项摘要及解锁确认 |
| [8fefde54bdf8fc2e](out/8fefde54bdf8fc2e/live.log) | [照片同号](out/8fefde54bdf8fc2e/panel.json)。QUP 锁错误消失，STEP 23 后未见首次 HandleEvent 返回，23.915 秒出现 900E。没有卷请求 | A 槽、五项摘要及解锁确认 |
| [a261b6fedf4ad036](out/a261b6fedf4ad036/live.log) | [照片同号](out/a261b6fedf4ad036/panel.json)。USB STEP 23 仍在，首次事件返回与定时中断采样均不可见。未见传卷设备 | A 槽、五项摘要及解锁确认 |
| [4661e88d5db09cc0](out/4661e88d5db09cc0/live.log) | [07:41:54 同号照片](out/4661e88d5db09cc0/panel.json)显示首次 HandleEvent 中的 UsbfnDwc3Dxe+0xA84C，Stall(10 µs)。没有读卷请求 | A 槽、五项摘要、CE 与解锁确认 |
| [cf650f7ddc5ceaaa](out/cf650f7ddc5ceaaa/live.log) | 主机观察到 900E，未取得屏摄。回到全零序列号 fastboot 后只做了重启 | A 槽及五项摘要相同。同一次开机的解锁未核实 |
| [f9bc7b96a5300335](out/f9bc7b96a5300335/live.log) | 正常 fastboot 直接临时引导。[08:02:22 同号照片](out/f9bc7b96a5300335/panel.json)显示 UTMI 及三次 WC 设置，已经越过 DCTL 复位。未见读卷请求 | 与第十一轮恢复时 A 槽及五项摘要比对一致，CE 与解锁确认 |
| [9cd9573a5ca57526](out/9cd9573a5ca57526/live.log) | [08:15:42 同号照片](out/9cd9573a5ca57526/panel.json)四个 SCM MBOX 字段均为 0000，未见 Mailbox 14。USB 23，EP RINGS 2。提交后 26.899 秒主机见 900E，零读卷 | C.11 A 槽启动编号改变，五项摘要一致，CE 和解锁确认 |
| [dd6ff5789613ddd3](out/dd6ff5789613ddd3/roundtrip-20261217-095152.json) | [08:52:34 同号照片](out/dd6ff5789613ddd3/panel.json)显示 DCTL 10F00000，DSTS 00D20001，控制器仍停机。EP0 OUT 环地址 C05ED000，最后一次记录 W> C80C 00000406。约 26.93 秒主机见 900E，未枚举、零读卷 | C.11 A 槽启动编号改变，五项摘要一致，CE 和解锁确认 |
| [d7341e232dc215ec](out/d7341e232dc215ec/roundtrip-20261217-101559.json) | [09:16:46 同号照片](out/d7341e232dc215ec/panel.json)中 DCTL 90F00000、DSTS 00020001。RUN 生效，控制器已退出停机。[Mac 端口日志](out/d7341e232dc215ec/hs04.json)记录三次设备创建失败，随后枚举出 900E。零读卷 | C.11 A 槽、启动编号改变、五项摘要相同、CE 解锁，[拔线后无线连接确认](out/d7341e232dc215ec/wireless-return.json) |
| [b98ffe80d6976d3f](out/b98ffe80d6976d3f/panel.json) | EP0 命令读回完成，未见 OUT。[Mac 三次 Address Device 超时](out/b98ffe80d6976d3f/usb-host.json)，零读卷 | C.11 A 槽、五项摘要相同，同次开机解锁确认 |
| [13aa4a4997074613](out/13aa4a4997074613/panel.json) | QUE、RET 可见。C.11 入队调用已经返回。[Mac 在 14.213、16.345、18.543 秒超时](out/13aa4a4997074613/usb-host.json)，[零读卷](out/13aa4a4997074613/usb-transfer.jsonl) | 原 A 槽、五项摘要、CE 及无线调试确认 |
| [f53d63a3ad76f907](out/f53d63a3ad76f907/live.log) | [13.222 秒首次枚举到 1209:0001](out/f53d63a3ad76f907/hs04.json)，通过描述符筛选。电脑端 USBDeviceHandle 没有 __exit__，[未能认领接口](out/f53d63a3ad76f907/usb-transfer.jsonl) | 自动回 A 槽，五项摘要一致，后续 CE 解锁确认 |
| [3617fbcbc1e28b73](out/3617fbcbc1e28b73/live.log) | [手机记录](out/3617fbcbc1e28b73/usb-transfer.jsonl)收到 SET_ADDRESS 61、写地址 61、SET_CONFIGURATION 1，握手通过。167 条 USB 事件、212 条 DXE 事件，两个丢失计数均为零。[串口日志](out/3617fbcbc1e28b73/firmware.log)已安装 FAT，阶段 2 返回 EFI_NOT_FOUND。零读卷 | 自动回 A 槽，五项摘要、CE 和解锁确认 |
| [c36213276a89bfef](out/c36213276a89bfef/live.log) | 手机记录 USB0 匹配数 1 → 2 → 1，沿用已挂载的只读 FAT。DarwinBoot、1272×2800 视频参数、4 GiB 内存窗口、三卷分配通过。[手机确认 32 块](out/c36213276a89bfef/analysis.json)。第 33 次请求触发主机文件变量复用错误 | 自动回 A 槽，五项摘要、CE 和解锁确认 |
| [d78447ab8de91b64](out/d78447ab8de91b64/live.log) | [完整收卷回执](out/d78447ab8de91b64/transfer-summary.json)记载手机收到全部 8,262 块，356 秒。[11:39:52 同号屏摄](out/d78447ab8de91b64/panel.json)已进入 ExitBootServices 回调。未证实回调完成、XNU 接管或三卷挂载 | 手动重启，A 槽及五项摘要相同，CE 解锁，无线调试已连 |
| [8b9e20e00c4e3b1a](out/8b9e20e00c4e3b1a/panel.json) | [正式 XNU 首次拍到根卷](REVIEW-121122.md)，在 bsd_init 的根卷认证处停止 | 原 A 槽、五项摘要、解锁确认 |
| [1e6a7be98b791344](out/1e6a7be98b791344/panel.json) | [三卷挂载和 PID 1](REVIEW-122817.md)，本地所有者验证通过，AMFI 等待 PMGR 服务失败 | 原 A 槽、五项摘要、解锁确认 |
| [4ca448904667cc01](out/4ca448904667cc01/panel.json) | [实发指令与屏摄对应](REVIEW-124725.md)，PMGR 启动时本地读回调用发生 PAC 异常 | 正常回原 A 槽，五项摘要确认 |


自 F53D 起，[USB0 交接](PlrUsbSid.h)在原板级驱动发布设备树前记下 SID 0x40 的旧映射。只有 HAL 登记后确实出现两个精确匹配项、旧项未变、新项位于此前首个空位时，才撤销旧项的有效位。保留其他设备、上下文和共享映射。[C.11 适配](usb_debug.py)采用实机 USB 2.0 的时钟和 LPM 设置。两处改动合并上机，单凭枚举成功无法区分各自贡献。[主机检查](evidence/usb-111925/check.sh)只涉及修改的寄存器和映射条件。Mac 打开句柄现使用 contextlib.closing，接口单独认领并释放。

[09:16:46 复盘](REVIEW-091646.md)保留早期判据。下文按历史顺序介绍各轮画面。自 B98FFE80D6976D3F 起，屏幕底部逐寄存器日志由分阶段标记和延时采样接替。

第五轮起使用高通 [DTFramework](vendor/qualcomm/README.md) 和原厂 C.11 树，按实机 ABI 安装查询协议。若 Mailbox 初始化失败则跳过依赖该接口的 SCMI 调用。第五轮进入后续驱动，只能证明越过第四轮取指故障位置，尚无 Mailbox 与 SCMI 的成功返回值。

第七轮的 79D2 对应 QupDxe。其 0x23d4 传入 13 字符的 QUPGlobalLock，I2C 和 SPI 也引用同名锁。扩展名按全长匹配。140013FFF 恰为 DarwinBoot PE 的首选地址末字节，DXE 支持换址，未扩大可用内存范围。照片没有证明这些提示与枚举失败存在因果关系。

第九轮按实机设备树的 maximum-speed 选择 high-speed，仅在 Mu 的内存变量服务中设置 USB 速度。首次事件调用超过 250 毫秒时利用现有定时中断采样，IRQ PC、IRQ LR 和 STALL AT 各自前 8 位是模块编号，后 8 位是模块内偏移。MS CALL 为毫秒和 Stall 次数，WAIT US 为最后一次请求的等待微秒数。初始枚举的 14 秒等待加 16 秒复位保护仅在接入时有效，已建立的传卷继续按每块成功进度延长看门狗。

USB STEP 23 进入等待，26 表示首次轮询已返回，24 表示已连接，25、27、28 分别表示超时、枚举错误及传输错误。MS POLL 高低各 32 位为等待毫秒数与调用次数。FIRST 和 EVENT 分别保留首个与最近的事件，按类型、大小、附加值及标识分成 8、8、16、32 位。CTL STS 显示 DCTL 和 DSTS，CFG EVT 显示 DCFG 和 GEVNTCOUNT0。只读观察，未设置控制器寄存器。

第十轮的 A84C 是 23 处共用的轮询点，500 ms 限频下的第一次采样无法指明最后正在等待的寄存器。第十一轮起，在同一完整镜像中记录 DWC WAIT 的首末两个上层返回点，38C8 为控制器复位，3D04 为 EP0 起始命令，3E08 和 3E68 为控制端点配置与传输资源。仅在已核对版本的驱动栈帧内取一次上层返回地址。无法确认则保留 A84C。DMA WC 仅计首次 HandleEvent 期间驱动成功设置写合并属性的次数和最近地址，不能证明 DMA 完成。

HS PATH 前半表示易失变量配置状态的低 32 位，后半的 1、2、4、8 分别表示 UsbConfigDxe 的 6A6C、6A84、6AC0、6AF4 四个等待点。最后两个只在 UTMI 分支中执行。若均已执行，并识别到有效 DWC3 控制器，按 PLR110 的 snps,dis_u2_susphy_quirk 将清除 GUSB2PHYCFG0.SUSPHY 的操作提前至首次复位前。USB2 PHY 保留修改前后的读值。此项不更改闪存或持久变量，固件原有的复位、端点命令和超时仍由高通驱动执行。

第十二轮读值前后均为 00102500，SUSPHY 本就为零。第十三轮去掉了这段写入逻辑。DWC WAIT 只报告曾经调用 Stall 的操作，后续命令立即完成时不会更新。DMA WC 计数 3 对应事件缓冲、EP0 OUT 和 EP0 IN 传输环页。EP RINGS 更新到 2 表示两个环的上下文分配都已返回。

第十三轮使用[本机 C.11 固件](c11-provenance.json)中的七个驱动。原厂 APRIORI 中 MailboxDxe 先于 ScmDxeCompat。Mu 只在本轮 RAM 内调整顺序。SCM MBOX 从左到右每四位分别是共享内存服务入口、SCM 入口、MailboxDxe+4438 查找 SCM 的实际返回值、Mailbox 入口的低 16 位。FFFF 表示未观察到该步骤。0000 表示相应调用成功。SCM 查找成功不代表 USB 自动恢复。

[本轮恢复后的原厂日志](out/9cd9573a5ca57526/stock-recovery.json)也有 Mailbox 14，原厂仍然完成了开机。该记录的 kernel crash Fulldump 为 ColorOS 的上次复位分类，不能据此认定已执行 XNU。照片的 0x144: 0x4 来自 UsbConfigDxe+0xA1CC 记录 PHY 配置表的迭代位置。+0xA1DC 返回 1。C.11 的 hs_phy_cfg 有四个占位项。原始警告输出保留。

第十四轮起只在完整引导的第一次 HandleEvent、两个 EP0 环上下文分配后记录 UsbfnDwc3Dxe 的 IoLib 访问。调试副本的[构建方法](usb_debug.py)和[日志实现](PlrUsbIo.c)只用于已核对的 C.11 文件。原件另存，构建清单分别记录两个摘要。画面底部最多十行，按前两位十六进制序号排序，重复读取同一寄存器合并。R 是读，W 是写，橙色 > 表示进入，绿色 + 表示 CPU 已返回。读前的零为占位。CPU 访问返回不能证明控制器完成 DMA。

| 屏显 | 含义 |
|---|---|
| USB IOMM | 前四位中首字节是 UsbConfigDxe 的域标志，次字节来自 +0x4280，表示挂接 USB0 的结果。0101 只证明该接口返回成功。FFFF 未取得结果。 |
| EVT OUT 和 DMA WC | 事件页、EP0 OUT 页与最近一次写合并分配地址。 |
| C720 | 启用控制端点。 |
| C804、C808、C80C | EP0 OUT 命令参数及命令，低位 406 表示提交 STARTTRANSFER，回读时关注 bit 10 是否清零及 bits 15:12 的结果。 |
| C704、C70C | 控制与状态。C704 bit 31 为 RUN_STOP。 |

### 08:52:34 后的启动顺序

[实机照片](logs/panel/IMG_20261217_085234.preview.jpg)中 C704 的 bit 31 为零，C70C 的 bit 22 为一。原厂 C.11 在 +3EEC 先调用 +6A6C 准备 EP0，之后 +61A0 才写 RUN。+9164 调用 IoLib，+BF2C 执行实际写入，+BF3C 调用后置记录。末行橙色只能将范围缩到两次可见记录之间。

[D7341E232DC215EC 的改动](out/d7341e232dc215ec/c11-provenance.json)参考 [ios-mh2lm 0114](https://github.com/shenli99/ios-mh2lm/blob/28072cbbf4fdc34bc222342d07acbebb41138517/xnu/patches/0114-mh2lm-usb-arm-after-run.patch)。[驱动适配](PlrUsbIo.c)在启用两个控制端点后写一次 RUN，使用 C.11 的等待函数检查 DEVCTRLHLT，最长 100 ms。随后复读 DCTL 和 DSTS，确认正在运行且控制器就绪，才调用原来的 EP0 初始化函数。DWC3 初始包长及驱动记录都跟随 USB2 的 64 字节。C.11 +9D0C 依据 RUN 位自行选择命令完成通知，预期 0506 的 bit 8 为 CMDIOC。若发生等待超时则撤销 RUN 并报告错误。

若画面出现 A0 和 A1，它们取自本轮由驱动分配、并在 C804 中选中的 OUT 描述符页。A0 显示 SETUP 缓冲地址的低 48 位，A1 依次为控制字低 16 位和长度字。原始两个 64 位值在握手后经 USB 上报。读到描述符仅证明 CPU 能访问这段内存。

## 独立临时引导

自第 28 轮起，按机主要求执行 `python3 -B independent.py --once <未发送的新编号>`。通过 libusb 选择目标一加后执行 `adb reboot bootloader` 和 `fastboot boot`，三卷由独立进程按需提供。报告引导命令结果即结束本轮对话，等机主反馈再分析。无需等待传输或反复询问，禁止自动重复发送。

不查询槽位、解锁状态或分区摘要，不自动观察回系统，不追加重启命令。保留临时镜像的日志和原有异常复位路径。只使用 RAM 引导，严禁刷写、擦除和切槽。早期轮次的恢复记录只作历史参考。
