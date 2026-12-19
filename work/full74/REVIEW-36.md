# 第 36 轮 · 首个 SpringBoard 的退出路径

实发 [12a4650792684d10](out/12a4650792684d10/boot.json)，iOS 18.6.2 D74AP 22G100。三卷 [38 段全部通过校验](out/12a4650792684d10/transfer-summary.json)。Mac 收到 [550 行 XNU 日志](out/12a4650792684d10/xnu.log)，共 40,027 字节。本轮确认了发出信号的具体调用。备用界面的身份和 T165 后失去进度的原因仍待查。

## 同一轮的时序

以下采用 2026 年 12 月 18 日 Mac 接收时刻（JST），包含 USB 缓冲延迟。

| 时间 | 观察 |
|---|---|
| 12:03:31.812 至 12:03:33.161 | [AKS 连接失败，系统密钥包加载失败](out/12a4650792684d10/live.log#L939)，keybagd 退出，等待状态 0x4700。之后还有用户进程执行，日志中的恢复模式字样没有证明真的重启 |
| 12:03:38.107 | [PID 26 执行 SpringBoard](out/12a4650792684d10/live.log#L1012) |
| 12:04:01.265 至 12:04:01.447 | [watchdogd 打开服务成功](out/12a4650792684d10/live.log#L1029)，PID 60 执行 backboardd |
| 12:04:45.202 | [backboardd 直接调用 kill(2)](out/12a4650792684d10/live.log#L1127)，目标 26，信号 9。原始 LR 0x101134f50，主镜像基址 0x1010b9000 |
| 12:04:45.562 | [PID 204 执行第二个 SpringBoard](out/12a4650792684d10/live.log#L1136) |
| 12:04:50.698 至 12:05:00.717 | [T155 到 T165](out/12a4650792684d10/live.log#L1140)，帧号维持 3，PID 1 调用数从 33,554 增至 39,878，看门狗计时从 148 到 158，IRQ 从 29/29 到 31/31，USB 轮询从 14,177 到 16,331。最后一行与机主读出的屏幕文字一致 |
| 12:08:15.398 | [USB 断开](out/12a4650792684d10/live.log#L1147)。此前约 195 秒无新日志，未见 panic、MACH Reboot 或第二个 SpringBoard 退出记录。断开原因不明 |

## 有哪些直接证据

- [两轮栈和板级配置对比](out/12a4650792684d10/analysis/alternate-shell.json)显示发送方返回偏移为 `+0x7bf50`，命中 [22G100 的第二个调用点](REVIEW-35.md#下一轮要区分的调用)。该块由 `_lock_blockSystemApp` 异步调度，在同一版本 backboardd 内可追到 `blockSystemAppForAlternateSystemAppWithCompletion:`。这支持切换备用系统界面的解释。收到信号的线程去掉共享缓存偏移后，8 个地址全部与第 35 轮相同，里面有 CoreServices 锁等待。接收线程的等待不能单独解释发送方的决定。
- [第 34 轮](out/d9b314e040df5f5d/xnu.log#L342)、[第 35 轮](out/4045aa59611fb99e/xnu.log#L343)、[第 36 轮](out/12a4650792684d10/xnu.log#L343)均出现 AKS 连接失败和 keybagd 异常退出。[本轮配置](out/12a4650792684d10/source/device/board.toml#L10)未选择 AppleKeyStoreState。临时 Data 与传卷记录第 0 段摘要一致，初始模板有 keybags 和 datamigrator 目录，没有系统密钥包或迁移偏好。初始模板不能代表引导中的实际文件状态。
- [从 D74AP 原始 OS 读出的元数据](out/12a4650792684d10/analysis/preboard.json)确认存在 com.apple.PreBoard。本轮 [进程日志筛选条件](out/12a4650792684d10/source/device/patches/xnu/plr-systemos-cache.patch#L8)只覆盖 PID 32 以内以及两个指定进程。无法凭没有 PreBoard 日志判断它是否执行。

## 社区先例与适用范围

1. [Trogdor 的 Coachz 实机记录 k39 至 k48](https://github.com/chiba233/Trogdor-ipadOS/blob/main/docs/hardware-tests.md#主屏幕k47k48)显示，首个 SpringBoard 被 backboardd 终止，附近有 PreBoard 启动和相同的密钥包加载失败。项目调整密钥服务状态适配后这组现象消失，继续处理首次 Data 迁移版本记录才显示桌面。该项目使用开发用的状态模拟，不能等同于实现了 [Apple 的密钥包保护](https://support.apple.com/zh-cn/guide/security/sec6483d5760/web)。
2. [同机型 Ace 6T](https://github.com/zhangxucheng018/UniXNU-ace6t)报告 iPadOS 17.7.11 的 SpringBoard 和设置可见。[其板级配置](https://github.com/zhangxucheng018/UniXNU-ace6t/blob/main/board.toml)和 [同版本 Nuwa 22G100 配置](https://github.com/pubglite55/UniXNU-nuwa/blob/a-track-ios18/board.toml)都引入 AppleKeyStoreState。Nuwa 使用 D64AP，[项目记录](https://github.com/pubglite55/UniXNU-nuwa/blob/a-track-ios18/README.md)仍注明显示问题。两者都没有证明 PLR110 的 D74AP 已跑通。
3. [ios-sweet 的迁移实测](https://github.com/dipa-studio/ios-sweet/blob/main/NOTES.md)在等待时仍持续提交大量画面。本轮 F3 后采样停止，尚不能将它归因于迁移耗时。

下一步优先对照同机与同版本的服务发布时序，沿用 [Nuwa 的进程观察范围](https://github.com/pubglite55/UniXNU-nuwa/blob/a-track-ios18/package/BootProcessProbe.c)，补录 PreBoard、keybagd、lsd 和迁移服务的启动与退出。分别观察首个 SpringBoard 是否仍被终止，以及 T165 后采样和换帧能否持续。保留正常信号、认证和迁移流程。本次只归档和分析，未重新引导。
