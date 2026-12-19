# 第 44 轮日志判读表

适用[合并触控候选 b8145b2954e53478](out/b8145b2954e53478/boot.json)。已由 fastboot 临时引导一次。实机结果见[本轮日志](out/b8145b2954e53478/live.log)和[采集摘要](out/b8145b2954e53478/boot-summary.txt)。

Mac 的[栈地址对照](evidence/rehearsal-44/README.md#快速定位采集到的栈)在 22G100 上会把可辨识的地址标成模块名与偏移。直接看退出栈的 `images` 以及最新采样的 `pc_image`、`lr_image`。未匹配的地址保留原文。

[新镜像回读](evidence/merge-44/build.json) · [原第 44 轮候选](out/cd551a1ab6777032/boot.json) · [上一轮实机](REVIEW-43.md)

## Mac 端故障记录

[离线演练与证据边界](evidence/rehearsal-44/README.md) · [第 43 轮日志截断后的模拟首报](evidence/rehearsal-44/cutoff/b8145b2954e53478/boot-summary.txt) · [本轮内核运行记录](evidence/rehearsal-44/result.json)

候选内核已在模拟硬件上实际执行到[三卷发布、IOAcceleratorES matches=1、挂载和 PID 1](evidence/rehearsal-44/full/b8145b2954e53478/cpu-apfs-console.log#L266-L317)。上机时请区分 `PLR exec 1 launchd`、`PLR PID1 cache map … result=0` 和 `hello, launchd UUID`。它们分别表明执行请求、缓存映射完成和用户态启动消息。

后续[服务模拟记录](evidence/rehearsal-44/README.md#共享缓存和服务)已出现 68 文件、83 区域映射成功，launchd 启动消息，SpringBoard、watchdogd 和 thermalmonitord 执行。首帧、触控和服务应答仍须单独取证。

引导进程会在当轮目录写出 `boot-summary.txt` 和 `boot-result.json`。窗口关闭不影响采集。查看[离线故障样例](evidence/rehearsal-44/cases.json)时，请留意 `simulation` 标记。键 `desktop_confirmed` 留空，退出码 0 只表示采集正常结束。进程意外中断时，可在本目录用 `python3 -B bootresult.py out/<本轮编号>` 从已有记录重读，不会触发重启或写入归档。

`xnu-rx.jsonl` 记录每次 Mac 串口读取的原始字节偏移、长度、当地时间及单调时钟。按 `offset <= 目标偏移 < offset + size` 找到对应收件记录。串口打开后即将原文写入 `xnu.log`，索引写入失败时保留原始采集。时间差只反映电脑收件，判定手机内核和看门狗的先后需使用它们各自的内嵌时钟。

| 看到的现象 | 可取的证据 |
|---|---|
| 引导或传输未完成 | `failure.phase` 区分 ADB、fastboot、介质准备和固件 USB。先看 `first_firmware_error`，再对照 `usb-transfer.jsonl` 中主机写出和设备收件的块数。 |
| 三卷发完，Mac 收到零字节 | 退出码 5。看 `xnu-usb.json` 的 `device_seen`、`state` 以及串口是否创建。采集器自身报错单列为 6。这个阶段仅凭主机无法知道内核停在哪一行。 |
| 已收到 panic | 退出码 7。保留 `first_panic` 与 `raw_panic` 两类起始偏移。按字节读 `xnu.log`，优先保留首报原文。终端断流或内核来不及发出首报时，仍可能只剩屏幕证据。 |
| 有日志却没有桌面 | `next_unconfirmed` 给出一项待确认的证据。再核对 `first_offsets`、每个服务最后一次执行后的应答、主队列失联、退出请求、退出栈和 `signal_contexts`。信号上下文单独保留，不能据此认定谁作出了终止决定。 |

[第 43 轮回放样例](evidence/rehearsal-44/full/b8145b2954e53478/boot-summary.txt)中的用户态数据全部来自旧日志。该轮 PID 164 [先正常请求退出，随后出现同一 PID 的 T240 任务行和 err=2](out/423a4a337ca36521/xnu.log#L882-L901)。同一个 T 是采样批次。读用户栈失败、跨退出或新执行、行被插入时，解析器把记录放入 `uncertain_samples`。优先看退出现场的 `exit_stacks`，再查同一进程的 `latest_samples` 与 IPC 对端。Mac 的收件间隔包含缓冲时间。

若只有 `last_task` 而没有新栈，核对线程号和 `superseded`。例如[第 43 轮 T280](out/423a4a337ca36521/xnu.log#L978-L1004)，backboardd 主线程 1406 没有展开栈，lsd 线程 1044 本轮读栈失败。先前的可读栈单列在 `previous_samples`。启动初期还没有共享缓存映射结果时，摘要显示最近两次 `cs_reads`。不要用 `ready` 推算文件完成百分比。

[22G100 的实际端口声明](evidence/rehearsal-44/jobs.json)显示两个 CommCenter 任务都有 watchdog、basebandd 和 coretelephony 端口，单凭这些名字无法判别所选任务。audiomxd 的 watchdog 在条件分支 `#Then` 里，旧清单中的 “2 ports” 只统计了顶层条件键。backboardd 的 HID、CARenderServer 和 display.services 均为 `ResetAtClose`，重启后要重新看到应答。

## 本次离线合并

- 保留 [Raphael 0122](https://github.com/Gsjsjzhznsz/UniXNU-raphael-iOS18-K20Pro/blob/0bab83ab2b8e2c98cd587ac88e3156cfe7f60b20/xnu/patches-11215/0122-topaz-empty-ioacceleratores.patch) 的发现思路和原生基类。第 41 轮同屏幕尺寸已完成 CPU 拷贝，保留原尺寸和边界检查。首次拒绝会记录行跨度、分配字节数和描述符长度。原生 50 个 HID 调用与 2 个 IOGPUFamily 调用已分开统计。
- [Raphael 记录的 CommCenter 依赖](https://github.com/Gsjsjzhznsz/UniXNU-raphael-iOS18-K20Pro/blob/0bab83ab2b8e2c98cd587ac88e3156cfe7f60b20/tools/renegade/root_tweaks18.py#L111-L118)说明 SpringBoard 仍需要它提供 XPC。直接从本机 [D74AP 22G100 的原版 launchd 配置](evidence/merge-44/jobs.txt#L3-L4)读到两个同名任务，均运行同一个程序。蜂窝版需要 baseband 节点，非蜂窝版排除该节点。候选设备树未声明 baseband，预计选择后者，进程名本身无法区分。保持原版任务和温控，未删除服务、延长超时、改写应答或伪造传感器。
- [单核启动日志和服务退出补丁](out/b8145b2954e53478/source/device/patches/xnu/plr-first-service-timeout.patch)在 USB 终端连通、全屏文本缓冲生效时，普通输出一次滚动 16 行，减少持有控制台锁时重复重绘。原始 USB 文本不裁剪。panic 和分区滚动仍逐行处理。SpringBoard 主动调用 exit(2) 返回非零时另记原始返回值和首次栈。SIGKILL 记录信号上下文，K 仍只统计 SpringBoard。
- [首报发送](out/b8145b2954e53478/source/device/package/PlrUsbLog.c)在第一次格式化 panic 后，利用已连接的 DWC3 会话直接尝试发送，复用单核试锁和原控制器时限。预算约 30 毫秒，最多 4096 次循环，不等待主机上线。已有在途字节仍先发送，首报可能早于普通缓冲日志到达。保留栈快照后的首报重印，已贴图时仅在空闲状态下复用屏幕。上限 511 字节，多服务详情可能截断。主机收到标记后会在 xnu-usb.json 写入原始日志的 panic_offset。字节数有变化时约每三秒更新。
- [回放测试](evidence/merge-44/receive-test.txt)使用第 43 轮原文加跨包、缺末尾换行的模拟首报。[内存队列测试](evidence/merge-44/panic-queue-test.txt)覆盖锁忙、主机离线、队列满、停滞和设备错误。真实 DWC3 和面板效果仍待实机验证。

### 仍需实机区分的现象

[第 43 轮首个 backboardd 执行到退出](out/423a4a337ca36521/xnu.log#L489-L672)之间有 183 个换行。若全屏已满且主机连接，按 16 行一组腾出文本空间能降低滚动次数。USB 到达时间受缓冲影响，尚不能据此认定原来的超时由滚屏造成。

[临时 Data](out/423a4a337ca36521/xnu.log#L210-L213) 已通过挂载和身份核对，[watchdogd 仍报告 role=0](out/423a4a337ca36521/xnu.log#L460-L465)。[模板本身](../data-seed/README.md#L26)没有系统卷组配对。本轮保留这份经过校验的空白 RAM 模板，不能据此断言所有服务都识别了它。若新栈指向迁移或按角色发现卷，再核对该路径。

## 按第一个缺失的回执排查

| 观测 | 解释和下一步 |
| --- | --- |
| [IOAcceleratorES](out/b8145b2954e53478/source/device/package/PlrCpuDisplay.cpp#L47-L73) 出现 `matches=1` 或 `existing=1` | 前者确认离线子类已能按原生基类枚举，后者沿用既有服务。核对是否早于 backboardd 首次执行，再看它是否成功应答。出现 `unavailable rc=` 时先定位加载、注册或匹配错误。 |
| 已匹配，持续 `try=0` | 查 backboardd 首次应答、主线程栈及 SpringBoard 的 IPC 对端。相同 sleep 地址不能单独证明仍在轮询同一服务。 |
| `try>0` 且 `rejected>0` | 对照[接收条件](out/b8145b2954e53478/source/device/package/PlrGop22G100.patch#L325-L332)，核对 1290×2796、BGRA、planes=0、行跨度和缓冲区长度。检查实际尺寸是否含对齐填充。 |
| 帧提交后 S、F、R 持续背离 | 对照[提交、退队、失败计数](out/b8145b2954e53478/source/device/package/PlrLegacySupport.cpp#L27-L35)与 CPU 拷贝。孤立采样允许有在途帧。 |
| `F>0` | 看 [S3910 启动和首次接触](out/b8145b2954e53478/source/device/package/PlrTouchTransport.cpp#L119-L194)，再核对[首次 HID 报告](out/b8145b2954e53478/source/hid-path/PlrTouchDevice.cpp#L115-L125)的按下和松开，以及同次操作的界面反应。F0 时触控仍可能在等首帧。 |
| T300 后 H 停止 | [定时采样按设计结束](out/b8145b2954e53478/source/device/patches/xnu/plr-idle-timer.patch#L98-L104)。T300 结束进度采样并释放原有电源断言，T320、T360 仅额外读取计时及看门狗报到数。结合服务应答和 PLR FIRST 判断。 |

## 分开追踪看门狗的每个服务

[第 43 轮](REVIEW-43.md)命中 userspace watchdog timeout。[两次处置之后](out/423a4a337ca36521/xnu.log#L1027-L1047) audiomxd 有一次成功应答。backboardd、thermalmonitord、CommCenter 到日志中断前均未见恢复。即使 backboardd 恢复，另外两项仍可能各自升级。优先保留首条 panic 的原文和服务名单，避免用日志末行代替名单。

22G100 的 [watchdogd 超时首句](evidence/watchdog-065801/watchdogd.dis#L7983-L8027)含有 `no successful checkins from 服务名 (次数 induced crashes)`。收到这段完整原文才写出 `watchdog_service` 与 `induced_crashes`，同时保留紧随的上下文和队列原文。[后面的服务表](evidence/watchdog-065801/watchdogd.dis#L8077-L8136)可能包含已正常应答的服务。只有表格或残缺首句时，摘要不推断触发者。

原版 watchdogd 按服务记录[轮次超时](evidence/watchdog-065801/watchdogd.dis#L2286)、[处置计数](evidence/watchdog-065801/watchdogd.dis#L8309)、[升级判断](evidence/watchdog-065801/watchdogd.dis#L7956)和[成功后清零](evidence/watchdog-065801/watchdogd.dis#L1946)。侧对话核对的原版阈值为 2。保留原看门狗和温控。可对照 [Raphael 的 CommCenter 个案](https://github.com/UniXNU/UniXNU/blob/46e733132a52b16fb92f12802cfbe244814e6f2b/docs/devices/raphael-guowenye.md#L219)，其 iPadOS 17 结果只作参考。

## 采样限制与历史基线

- [采样表](out/b8145b2954e53478/source/device/package/PlrBootSample.c#L40-L51)沿用 11 个固定槽位。将 migrationpluginwrapper、PreBoard 和 installd 的定时采样槽换给 thermalmonitord、CommCenter 和 audiomxd。三项新增服务追踪首线程、所有者及可见的 IPC 对端。PLR active 是可运行状态下的用户栈快照，不能单凭该标记判断死锁。零帧且 USB=2 时通常在 T120、160、200、240、280 采样。
- SpringBoard 的 wait-status=ffffff00 对应低 8 位退出码 255，无终止信号。来源未确定。
- 侧对话回放的第 34、35、36、37、38、40、41 轮，从 backboardd 首次执行到 CPU 首次拷贝，Mac 收件间隔依次为 49.80、41.37、41.43、42.32、50.67、51.35、50.63 秒。第 40、41 轮首次拷贝到 HID 集成约 0.64 秒。收件间隔受缓冲影响，不作超时判据。此前轮询最多约 30 秒，移除它能节省的实测时间仍待确认。
