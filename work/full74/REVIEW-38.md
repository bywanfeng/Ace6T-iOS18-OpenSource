# 第 38 轮 · 苹果标志停留与 USB 断流

一加 Ace 6T PLR110，D74AP 22G100，[实发 3fba19ab47340b18](out/3fba19ab47340b18/boot.json)。机主确认苹果标志一直在，没有进度条和文字。未确认进入设置向导、桌面或本次恢复结果。

**已经定位了屏幕文字消失的代码错误。当前最值得查的是首帧后约 20 秒发生的系统活动和 USB 断流。** 最后十秒内显示提交停止增长，PID 1 与 USB 轮询仍在增长。日志消失后的 CPU 状态仍缺独立证据。

## 同轮证据

时间为 2026 年 12 月 18 日 Mac 接收时间（JST），包含设备和主机缓冲。

| 时刻 | 观察及限度 |
|---|---|
| 13:59:13 至 14:05:53 | [临时启动通过](out/3fba19ab47340b18/worker-once.log#L2)。[整卷回执](out/3fba19ab47340b18/transfer-summary.json)确认 38 段、8,262 块、8,659,980,407 字节。之后 XNU 接管控制器，传卷与内核日志是两个阶段。 |
| 14:06:22 至 14:07:54 | [内核串口](out/3fba19ab47340b18/live.log#L699)、[同版本 Data 偏好回读成功](out/3fba19ab47340b18/live.log#L811)、[MKB 初始化完成且 keybagd 退出状态为 0](out/3fba19ab47340b18/live.log#L955-L956)。 |
| 14:07:59 至 14:08:05 | [SpringBoard 26、backboardd 60、lsd 102、看门狗打开、迁移服务 105](out/3fba19ab47340b18/live.log#L1020-L1055)。执行记录无法证明应用界面已启动完成。 |
| 14:08:35 至 14:08:48 | [已有 CPU 防空闲休眠请求，迁移服务 105 退出 0，210 再次执行](out/3fba19ab47340b18/live.log#L1085-L1096)。本次未收到上轮的迁移插件包装进程、第二个 SpringBoard、PreBoard 或 Setup 执行记录。 |
| 14:08:52 至 14:08:54 | [请求点亮显示、首帧完成、队列退队、临时默认表面释放](out/3fba19ab47340b18/live.log#L1105-L1109)。[launchd 宣布早期启动完成](out/3fba19ab47340b18/live.log#L1149)。 |
| 14:08:55 至 14:09:10 | [T140 到 T155](out/3fba19ab47340b18/live.log#L1151-L1164)。从 T145 开始连续三次 F3 B0 R3 S3 X0，已提交的三帧均退队，采样时绘制空闲。同期 PID 1 调用数 31,194 → 40,956，软件看门狗回调 27/27 → 29/29，USB 轮询 11,413 → 13,581，E0。没有第四帧成功提交的记录。 |
| 14:09:10.914 至 14:20:38 | [最后一条是 disk3 事务统计](out/3fba19ab47340b18/live.log#L1166-L1167)，flush 255 µs。14:19:23 [EP0 只读请求超时](out/3fba19ab47340b18/analysis/ep0-status.jsonl)，约 688 秒无新行后 [USB 断开](out/3fba19ab47340b18/xnu-usb.json)。共收到 40,910 字节、570 行，未收到 panic、重启、vnode 耗尽或压力杀进程记录。 |

## 每次为什么接近同一时刻

后续更正见[第 41 轮的时间对齐](REVIEW-41.md#先校正时间线)。下表的 launchd 一列计量 Mac 收到文本后的时长。第 38 轮该文本本身约晚到 56 秒，原先从这一列推算的 20 秒窗口不能用于判断系统超时。

[计算脚本](evidence/stall-38/compare.py)对齐各轮首次发生的事件。[逐行时刻与差值](out/3fba19ab47340b18/analysis/phase-window.json)均以末条实收内核日志为终点，单位为秒。T 是采样线程累计请求的休眠秒数，不能当作精确开机秒数。

| 轮次 | 最后 T | 串口横幅后 | 看门狗打开后 | 首帧后 | launchd 早期完成后 | 首个桌面进程收到信号 9 的记录 |
|---|---:|---:|---:|---:|---:|---|
| 34 | 140 | 178.333 | 61.565 | 10.510 | 10.360 | 有，另有 Data 不足 |
| 35 | 160 | 173.186 | 54.859 | 12.596 | 11.661 | 有 |
| 36 | 165 | 177.631 | 59.711 | 17.840 | 16.421 | 有 |
| 37 | 180 | 195.214 | 75.494 | 19.874 | 19.382 | 未收到，有进度条 |
| 38 | 155 | 168.871 | 66.116 | 17.033 | 16.349 | 未收到，无进度条 |

第 36 至 38 轮都以五秒周期采样。若下一条心跳按期到达，从末条日志至下个应收心跳的三个窗口，在首帧后 19.874 至 21.313 秒重合。在 launchd 早期完成后 19.382 至 20.629 秒也重合。两事件相距太近，尚不能选定触发方。该计算用于安排采样，无法证明存在精确的 20 秒超时，也不能替代死锁时间。早两轮采样间隔为 20 秒，第 34 轮甚至在预计下一采样点后仍收到其他行。

## 现有证据支持哪些方向

1. **桌面可能在等启动服务。** 本轮画面停止更新时系统仍有活动，且三次采样没有未退队的提交。缺少新画面的原因可能在提交前。PID 102 的信任缓存查询返回 0，不能据此证明应用注册已结束。[Raphael 实机](https://github.com/UniXNU/UniXNU/blob/137740473de6ce9026484f69eb3c5d1703cf77ee/docs/devices/raphael-guowenye.md#L217-L219)出现仅两帧时 SpringBoard 等待应用注册数据库的情况。[另一次采样](https://github.com/UniXNU/UniXNU/blob/137740473de6ce9026484f69eb3c5d1703cf77ee/docs/devices/raphael-guowenye.md#L609-L610)中即使 vnode 目标调至 8192，720 秒时仍在等待。需要本机服务等待位置才能归因。
2. **USB 日志会单独失效。** [Sirius](https://github.com/UniXNU/UniXNU/blob/137740473de6ce9026484f69eb3c5d1703cf77ee/docs/devices/sirius-huajifruit.md#L759-L765)约 155 秒丢串口，328 秒仍在运行。[本机轮询](out/3fba19ab47340b18/source/device/package/PlrUsbLog.c#L76-L107)遇到控制器错误或截止时间超限会转入状态 3 并停止处理事件。正常数据与 EP0 共用这段逻辑，EP0 超时不能独立证明 CPU 已停止。[同源实现](https://github.com/ljhhkx529/QcomXnuUsbDebug/blob/de6d7548cf85f7c4f10eee3d6936790eb30bf97d/docs/sources-and-evidence.md#L32-L35)收过 521,381 字节。尽管本机五次均在 39,025 至 40,910 字节间，目前没找到 40 KiB 截断条件。
3. **内核资源压力有可修的配置差异。** [实发板级配置](out/3fba19ab47340b18/source/device/patches/xnu/bcm2837-machine-config.patch#L122)继承 1024 的 vnode 目标限制，原 ADT 没有覆盖。XNU 在可释放模式下可临时扩容到两倍。[同配置项目](https://github.com/xVanTuring/UniXNU-qemu/commit/5d8f5b586c420c75b95ef9c26c7408739485beb8)约两千个在用节点时发生压力杀进程。[Nuwa](https://github.com/pubglite55/UniXNU-nuwa/blob/3a90d559b9b390a7382b094af158eec246d3623c/scripts/make-sheng-adt.py#L181-L186)也按内核管理的 4 GiB 配置。第 36 轮已确认是 backboardd 发出 kill，本轮没有 vnode 耗尽证据。
4. **休眠与调度停顿需区分。** [无输入后休眠的先例](https://github.com/xVanTuring/UniXNU-qemu/blob/97b75b1f63c6b7e895cd7646029db741d5fe5488/README.md#L114-L132)发生在另一环境。本机 T120 已拿到防空闲休眠请求，但没有完整的[平台唤醒实现](https://github.com/UniXNU/ArmCpu/blob/5f3702697ed80fd2e98594de1af7e32b4b77b08b/ArmCpu.cpp#L1212-L1235)。保留温控、低电及看门狗。不能用关闭保护来推定原因。
5. **几条醒目的日志不能单独定因。** [Marble 的日志](https://github.com/FoXLinne/UniXNU_marble/blob/29784c995c5f9e50110e3edcddcf8863d2592d8f/records/multicore_desktop.log#L90-L118)中同样报告默认表面不存在，随后 73 帧全部退队，另有[桌面截图](https://github.com/FoXLinne/UniXNU_marble/blob/29784c995c5f9e50110e3edcddcf8863d2592d8f/records/multicore_desktop.png)。本机首次 APFS class 1 拒绝后仍出帧，第二次后仍有约 13 秒心跳。无 SEP 的 RAM Data 仍可能影响特定服务。fmflocatord 被降到空闲优先级后还有两次心跳。

## 第 39 轮候选与代价

- [第 38 轮文字区](out/3fba19ab47340b18/source/device/patches/xnu/plr-verified-root.patch#L99-L103)在 2800 高度扣掉 144 像素，实际 2656。[新加的守卫](out/3fba19ab47340b18/source/device/patches/xnu/plr-frame-progress.patch#L8)只接受 2800，导致状态行和重启摘要可能一起被挡住。[修正后的代码](out/76a72b005ae9e0bf/source/device/patches/xnu/plr-frame-progress.patch#L8)接受这两个高度，保留地址、行宽和字符范围检查。静态帧会留下小块诊断文字，下一次正常换帧可覆盖。
- [读回配置](evidence/stall-38/build.json)确认两种镜像均将 vnode 目标调至 66,560，取自 XNU 的 4 GiB / 64 KiB + 1024。给文件和目录缓存更多空间会增加内核内存开销。新增 VFS 行同时记录目标、实际数量、空闲节点与可用页数。没有把 16 GB 物理内存全部分给内核。
- [显示与休眠标记](out/76a72b005ae9e0bf/source/device/patches/xnu/plr-first-frame-window.patch)增加 G（硬件定时器中断累计低 32 位），W 和 I 仍是软件看门狗计数。进入 IOCPUSleepKernel 时尝试写入 CPU SLEEP。标记依赖已有空闲帧，可能被后续画面覆盖。屏幕不依赖 USB，但状态行仍需调度。
- [服务采样](out/76a72b005ae9e0bf/source/device/package/PlrBootSample.c)参照 [Nuwa](https://github.com/pubglite55/UniXNU-nuwa/blob/3a90d559b9b390a7382b094af158eec246d3623c/package/BootUiTraceProbe.c#L114-L158)，在第一次采到帧时、再过 10 秒和 15 秒各尝试一次。最多观察七个服务各 32 个线程。仅对等待中的首线程候选读最多十层，输出去除滑移的共享缓存位置。线程可能变化，采样可能部分缺失。独立工作线程会消耗少量 CPU 和内存，遇到缺页可能漏掉下一次采样。没有暂停进程或让显示和 USB 等待结果。
- 继续使用本轮同版本空白 Data。进度条消失本身不能证明已完成迁移，仍需验证注册、容器及实际交互。保留设置向导及认证逻辑。没有启用全局禁止休眠，没有延长 USB 关中断窗口。

## 下一次真机如何判读

| 现象 | 优先动作 |
|---|---|
| USB 断流后 T、G 仍增长，U3 或 E 非零 | 先查 USB 轮询退出原因。若 U2 且轮询还增长，查 CDC 发送、主机接收及挂起状态。 |
| 画面静止，采样仍推进，F、R 和提交计数相等 | 对比 PLR task、PLR wait 与 PLR panel。用 [22G100 缓存工具](evidence/init-173749/cache22.py)按滑移 0 解码非零地址，区分持续扫描与重复等待。 |
| 提交数增长但退队数落后，或绘制长期占用 | 对照提交、拒绝、软件刷新和电源事件，查显示队列或拷帧。 |
| 出现 CPU SLEEP | 已进入 CPU 休眠路径，继续查触发请求和唤醒能力。 |
| 屏幕和 USB 同时停止，未见睡眠标记 | 调度、定时器和控制器访问仍可能。单个静态计数不足以锁定死锁或断电。 |

默认 [76a72b005ae9e0bf](out/76a72b005ae9e0bf/boot.json) 保持原启动参数。触控版 [b3139bbcf57788af](out/b3139bbcf57788af/boot.json) 仅多开 plr-spi4=1。二者内核相同，保留原信任缓存与三卷，均未提交。最近实发仍是第 38 轮。需机主要求后再临时引导。
