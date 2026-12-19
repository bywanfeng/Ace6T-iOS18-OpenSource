# 第 43 轮复盘与第 44 轮候选

[现场照片 185858](logs/panel/IMG_20261218_185858.preview.jpg)和[原图栈局部](evidence/watchdog-43/panel-stack.jpg)显示 PID 51 watchdogd。按[实发内核 423a4a337ca36521](out/423a4a337ca36521/boot.json)对照，调用链为 Mach 消息、IOUserClient、AppleARMWatchdogTimer、panic。返回地址 `0xfffffff008894814` 前一条指令调用 `_panic_with_options`，格式串为 `userspace watchdog timeout: %s`。[指令和符号](evidence/watchdog-43/panic43.txt) · [复算脚本](evidence/watchdog-43/panic43.py)

屏底 90 秒是系统进入 panic 后启用的保护时限。照片缺少最初的服务名单。Mac [收到了 95,157 字节](out/423a4a337ca36521/xnu-usb.json)，最后一条可见服务异常为 thermalmonitord，未收到 panic 正文。尚无法确认触发升级的完整名单。

## 区分三条故障路径

| 现场 | 证据 |
| --- | --- |
| 第 39 轮软件外设 WD1 到期 | [当轮栈](REVIEW-39.md)命中自制通道到期判断。第 43 轮命中用户态主动请求，T300 时 I60/60，watchdogd 对内核报到 19 次。|
| 第 42 轮等待 IOKit | [本轮 SoftwareAES 注册](out/423a4a337ca36521/xnu.log#L157)，[waitQuiet](out/423a4a337ca36521/xnu.log#L468-L469) 仅用 34 ticks，返回 0，busy=0。后续五次采样均 root=0。|
| 第 43 轮用户服务失联 | [首轮检查](out/423a4a337ca36521/xnu.log#L545)和[两次处置](out/423a4a337ca36521/xnu.log#L826-L831)的[记录](out/423a4a337ca36521/xnu.log#L1027-L1047)显示 backboardd、audiomxd、thermalmonitord 和 CommCenter 均被处置两次。audiomxd 随后恢复一次应答，backboardd 仍无法接收请求，thermalmonitord 主队列曾无响应。|

[设备 T60](out/423a4a337ca36521/live.log#L867) 到 [T300](out/423a4a337ca36521/live.log#L1609) 的计数差除以 19.2 MHz 为 242.248 秒，Mac 收件相隔 242.267 秒。未见持续快钟。[原版监控](evidence/stall-41/policy.txt)对 backboardd 默认 10 秒一轮、6 轮。首轮和两次处置的设备时间约 542.106、614.405、691.966 秒。用户态打印会延迟，日志中自开机以来的秒数不能充当单个服务的运行时长。T300 是采样上限，之后仍有系统输出。

## 首个有完整栈的显示阻塞

[三卷接收校验](out/423a4a337ca36521/worker-once.log)通过。[PID 60 退出](out/423a4a337ca36521/xnu.log#L672-L677)时栈减去 0x6870000 后进入 QuartzCore 0x18489e104。[调用链](evidence/watchdog-43/backboard-calls.txt)和[22G100 代码](evidence/watchdog-43/ca.txt#L50-L97)显示对 IOAcceleratorES 反复查询，失败时 sleep 100,000 微秒，上限 300 次，计划睡眠合计 30 秒。此时 FB 打开 4 次，swap、retire 均为 0。

PID 60、153、181 在 T160、T240、T280 采样时都有同一处 `__semwait_signal` 和 libc 返回地址。后两次缺少完整上层栈。前两次从 exec 到 SIGKILL 的主机收件间隔约 72 和 55 秒，单次轮询不足以解释整段。SpringBoard 26 在 BackBoardServices 等待回复，后以 `ffffff00` 退出，192 重新执行。T300 仍为 F0。触控在[首帧后启动](../../port-full74/device/package/PlrTouchTransport.cpp#L184-L194)，本轮没有实际触控和桌面证据。恢复结果未确认。

## 第 44 轮合并触控版

[cd551a1ab6777032](out/cd551a1ab6777032/boot.json) 已[回读](evidence/watchdog-43/build-44.json)，仅在电脑暂存，未引导。原启动参数、看门狗、温控、触控与卷布局不变。

- 参考 [Topaz](https://github.com/samadomenico010/ios-topaz/commit/f999958430ebe39df75533c24487354181ac390c)、[Raphael 0122](../ios18/raphael/xnu/patches-11215/0122-topaz-empty-ioacceleratores.patch) 和[同机首次发现时序](../board/new/board/package/Ace6tA829GpuSurvey.cpp#L80-L97)。复用 [UniXNU NativeOfflineAccelerator](out/cd551a1ab6777032/source/NativeOfflineAccelerator/NativeOfflineAccelerator.cpp)。[实发候选源码](out/cd551a1ab6777032/source/device/package/PlrCpuDisplay.cpp)在三卷发布成功后加载 IOGPUFamily，查原生基类和现有服务，已有匹配则保留。使用独立子类，仅供 CPU 显示发现，不声明 Metal 插件或 GPU 能力。[绑定](out/cd551a1ab6777032/source/NativeOfflineAccelerator/binding.json)按 D74AP 原版重算，168 槽签名与构造、析构、元类地址已在构建时检查。
- [panic 首行](out/cd551a1ab6777032/source/device/patches/xnu/plr-panic-reason.patch)在栈快照完成阶段重印，最多 511 字节。若看门狗再次升级，留意屏幕末尾的 `PLR FIRST`，仍可能截断多服务列表。尚未真机验证显示和 USB 回传。
- 下次同一轮先看 `PLR IOAcceleratorES matches=1` 或现有服务记录是否早于 backboardd，再看它首次应答与各失联服务，FB 的 swap、retire，最后看 S3910 真实输入。若仍失联，依据新栈和首条 panic 选择下一个故障点。
