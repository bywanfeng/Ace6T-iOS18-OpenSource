# 第 42 轮 · watchdogd 等待 IOKit 超时

[现场照片 174609](logs/panel/IMG_20261218_174609.preview.jpg)显示 PID 51 watchdogd，TID 548。用实发内核和该轮未剥符号文件复算，返回地址 `0xfffffff00bf0a7b0` 为 `IOService::waitQuietWithOptions+0x784`。前一条指令直接调用 panic。后续两帧是用户请求入口和 Mach 消息处理。[地址和调用指令](evidence/quiet-42/panic42.txt) · [复算脚本](evidence/quiet-42/panic42.py)

[三卷收讫](out/a41471c62a9154a0/worker-once.log)共 8,659,980,407 字节、8,262 块、38 段，接收端摘要通过。[三卷](out/a41471c62a9154a0/xnu.log#L157-L212)均完成挂载，isssd 为 1。Mac 收到 47,773 字节内核日志。

| Mac 接收时间 | 现场证据 |
| --- | --- |
| 18:44:18.453 | [PID 51 进入 waitQuiet](out/a41471c62a9154a0/xnu.log#L484)，请求 60 秒，busy=1，opts=1 |
| 18:44:39.972 至 18:44:40.270 | [T120 采样任务](out/a41471c62a9154a0/xnu.log#L532-L534)记录 root、ArmDTPlatform、defaults 各忙 1 次。采样线程晚于 T120 才完成遍历 |
| 18:45:17.980 | [最后一行](out/a41471c62a9154a0/xnu.log#L640)为 T170，F0，I33/33，E0，距等待入口的收件时间 59.527 秒 |
| 18:46:12.864 | [Mac 观察到 USB 断开](out/a41471c62a9154a0/xnu-usb.json)，断开时刻无法代表 panic 时刻 |

照片下方 Stackshot Succeeded 指本轮 panic 采集完成。日志没有证明发生栈快照断言、软件定时器到期或传卷故障。旧轮次缺少对应的 panic 栈，不能直接套用本轮结论。未取得本轮桌面、手指输入或恢复结果。

## 具体等待对象

实发内核中仅 AppleImage4 明确按名称匹配 defaults。其首次初始化路径在 `0xfffffff008fa4714` 构造 IOAESAccelerator 匹配字典，`0xfffffff008fa471c` 设无限等待，`0xfffffff008fa4720` 调用 waitForMatchingService。第 42 轮保留 IOCryptoAcceleratorFamily，未提供匹配的 AES 服务。现场采样和代码指向这一依赖。照片没拍到 panic 首行，也没有该匹配线程在超时瞬间的栈。

[Nuwa 的启动代码](../ios18/nuwa-locked/package/SoftwareAesProbe.cpp)记载了相同等待。[本机对应接口](../../port-full74/device/scripts/plr_aes.py)按 D74AP 22G100 的类大小、虚表、父类方法和元类地址绑定。保留 defaults、AppleImage4、签名检查、用户态和内核看门狗。

## 第 43 轮合并触控版

[423a4a337ca36521](out/423a4a337ca36521/boot.json) 仅临时引导。沿用第 42 轮参数和信任缓存。三卷发布成功后由独立线程加载原版加密框架并注册 NativeAES。选用 UniXNU SoftwareAES 的 4a45326 软件密钥实现及 e060206 接口头，未启用从公开芯片标识派生密钥的实现。Nuwa d82fc19 的注册代码保持原样。空白临时 Data 没有 SEP 保护，不使用真实账号。

- [镜像内核回读](evidence/quiet-42/build-43.json)确认完整映射、零缺失、零占位、181 个虚表槽及 10 个原版函数调用。[主机核对](evidence/quiet-42/nist-43.txt)覆盖内置的 AES-CBC 128、192、256 位公开测试向量。内核自检和注册需实机验证。
- 先看 `SoftwareAES: IOAESAccelerator registered`，再看 `PLR quiet end ... rc=0 ... busy=0` 或持续 `PLR registry ... root=0`。前者表示自检通过并发出注册，后者检验等待有没有解除。若出现 `SoftwareAES: not started`，按 Nuwa 的失败编号查，-6 包括启动与自检失败。留意其允许的 start/stop 错误也可能来自父类启动失败。
- [第 43 轮的 panic 地址](evidence/quiet-42/panic-sites-43.txt)已按新布局重算。同一路径这次为 P04DE27B0。上一轮的 P04DDE7B0 仅适用于旧内核。
- 归档阶段发现输出脚本变量重名，已修正后重打包。4d29f3675d3c1d78 未发，不选。默认镜像仍属第 42 轮。

## 后续依赖

[T120 用户栈](evidence/quiet-42/userspace-42.txt)和[服务名](evidence/quiet-42/ipc-stubs.txt)显示 SpringBoard 26 在 FrontBoard 和 BackBoardServices 的消息调用，backboardd 60 在 IOHIDEventSystemOpen 查询 com.apple.iohideventsystem，lsd 103 在 UserManagement 查询 persona 列表。三个回复端在该次采样显示 peer=1。PID 1 可能仍持有尚未交付的服务端口，不能据此认定它死锁。SpringBoard 主线程 T120 到 T160 的线程号、切换数、CPU 计数及调用地址相同。T160 的其余栈没有传完，不能断定其他线程同期一直停住。

若 IOKit 已归静而换帧仍为 0，先对照上述请求是否完成、服务端口变化和 backboardd 的首次应答，再查显示与触控。若恢复换帧后卡住，按同一次启动的新栈判断应用注册与用户服务。第 42 轮日志还记录了 Data 角色为 0、audiomxd 和 CommCenter 没有按时回报，以及 thermalmonitord 主队列不响应，尚无证据证明它们触发本次 panic。保留温控及全部超时保护。
