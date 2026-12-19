# 第 31 轮合并镜像

2026-12-18 08:33 JST 打包的[临时镜像 8a377e79adf848ff](out/8a377e79adf848ff/boot.img)已实发。三卷校验通过，XNU 串口没有枚举。[第 31 轮复盘](REVIEW-075240.md)记录了原始照片、主机日志及故障定位。以下为构建时的设计记录。

[内核链接](out/8a377e79adf848ff/source/collection.json)记录未解析引用和桩函数均为 0，内核大小 85,983,232 字节。[本轮镜像清单](out/8a377e79adf848ff/boot.json)保存了内核和启动镜像摘要。[布局检查](out/8a377e79adf848ff/source/layout.json)通过，原生 __DATA 大小 0x178000，距首个保留驱动还有 0x5878 字节。[内核接入符号](evidence/community-log/native-hooks.json)使用重定位前的构建地址，只用于核对链接。

本轮针对[第 30 轮日志](REVIEW-065801.md)中两个不同的故障。PID 193 SpringBoard 先退出，PID 199 watchdogd 随后退出并引发内核 panic。watchdogd 的地址与缺少 IOWatchdog 的分支吻合。SpringBoard 首次触发断点的位置仍需实测。

## 显示和服务

[Nuwa](https://github.com/pubglite55/UniXNU-nuwa/blob/d82fc195e22df547770e56ae16648db91c1be429/package/LegacyDisplayProbe.cpp#L746-L779) 记录了额外的子服务导致 SpringBoard 找不到主屏的案例。[sweet 实机笔记](https://github.com/dipa-studio/ios-sweet/blob/main/NOTES.md)记录了屏幕缩放缺失引发 FBSDisplayMode 断点，补齐后曾见系统迁移画面。本机已有 3 倍缩放。[本机原版 22G100 对照](ANALYSIS-30-31.md)还显示主屏查找依赖设备树枚举和点密度。

- [PlrFramePort](../../port-full74/device/package/PlrCallers.cpp) 在打开真实扫描输出后向 IODeviceTree 发布 /arm-io/disp0。只给出 display-subsystem 和 4 字节 dot-pitch=460，关闭时撤下。460 属于 D74AP 的逻辑屏幕。继续使用 1290 × 2796 的逻辑画面、1272 × 2800 的物理屏和 5088 字节行距。
- [PlrLegacyStart](../../port-full74/device/package/PlrLegacyStart.cpp) 让原生帧缓冲成为这一端口唯一的显示子服务。PlrScanout 保持原独占关系，位于上一级。以此避免把额外的呈现服务和帧缓冲并列放进显示节点。
- 保留[看门狗适配](../../port-full74/device/package/PlrWatchdog.cpp)、[三个服务首次退出记录](../../port-full74/device/patches/xnu/plr-service-exit.patch)及 [16 × 32 大字](../../port-full74/device/patches/xnu/plr-console-2x.patch)。仅在已经完成过帧复制、文字控制台已暂停、没有正在写入的帧且系统进入最终重启路径时尝试将故障摘要写回原屏。

## Mac 自动接收内核输出

[Zeta](https://github.com/none24smu/UniXNU-zeta#usb-boot-logs) 在 SM8350 上验证了固件退出后重新枚举串口并接收 BSD 启动输出。PLR110 的传卷通道 1209:0001 在 PLR18END 后仍按原顺序停机。XNU 使用独立的 CDC ACM 通道 1209:316d，序列号 PLR110XNU。它和固件端点使用同一根线。

[适配脚本](../../port-full74/device/scripts/plr_usblog.py) 取自 [QcomXnuUsbDebug de6d7548](https://github.com/ljhhkx529/QcomXnuUsbDebug/tree/de6d7548cf85f7c4f10eee3d6936790eb30bf97d)，取用原有 DWC3、缓冲、状态读取及私有 DMA 域。按 [Nuwa 的 Darwin 24 线程模式](https://github.com/pubglite55/UniXNU-nuwa/blob/d82fc195e22df547770e56ae16648db91c1be429/patches/xnu-11417/nuwa-qcom-usb-debug.patch) 绑定首核。控制台只缓存，BSD 启动期间独立线程接管并轮询。保留原 120 秒复位窗口，期间继续尝试发送。没有加入远端执行命令、截屏或复位接口。

[板级参数](../../port-full74/device/package/PlrUsbSoc.h) 取自 [PLR110 实机设备树](../../device/live.dts#L25038)、[C.11 XBL 时钟基址](logs/xbl-dev.dts#L5717)及 [GCC 实现](../mu-panel/spi4/source/drivers/clk/qcom/gcc-alor.c#L1633)。USB0 的 SID 为 0x40。五路时钟寄存器相对 0x100000 的偏移依次为 0x39018、0x39090、0x39094、0x3902c、0x39028。第 30 轮的 [USB 记录](out/501d5638434915bd/dxe.jsonl#L203) 只证明固件停机前存在映射。若接管时仍有其他映射占用此 SID，驱动拒绝接管。它还要求时钟和供电有效、控制器已停机，且能给独立 32 KiB DMA 区建立独占转换。没有操作全局 SMMU 配置。

最初的 1 MiB 静态日志区令内核 __DATA 增至 0x274000，超过保留驱动的起始偏移 0x17d878，构建被[布局检查](evidence/community-log/static-layout.log)拦下。现在早期只用 16 KiB，线程启动后申请 1 MiB 内存，移交时保留已缓存的前缀。没有修改布局检查。缓冲已满或并发竞争可能丢字节，发送恢复后可查 QCOM USB LOSS。串口可用前若 XNU 停机，无法从 Mac 取出尚未传送的内存日志。

[Mac 采集器](xnuusb.py) 在本轮完整收卷后自动启动，只接受匹配厂商、产品和序列号的单一串口。最多等 90 秒，接入后记录至断开、15 分钟或 64 MiB。原始内容保存在本轮 xnu.log，文字同步至 live.log。xnu-usb.json 区分未枚举、未出现串口、未收到首字节和断开。可查看 [Ace6T 日志](Ace6T%20日志.command)。采集随独立引导任务运行，关闭查看器不影响采集。Mac 伪终端已验证分包、首尾字节、原文、实时视图、权限和断开处理。真机重新枚举和收到日志仍待验证。

## 看到什么就查什么

| 本轮信息 | 可确定的范围 |
|---|---|
| PLR USB 的 q=3 或 dom=5 | 前者代表时钟关闭，off 的各位对应上述五路时钟。后者代表 SID 已占用。结合 err 和 phase 判断，未执行的检查也可能是零。 |
| PLR USB 的 host=1 | 主机已配置接口并拉起 DTR。enq 只统计进入发送队列的量，电脑实收看 xnu.log。 |
| PLR FB 的 dt=1、reg、pitch | 节点已挂接、驱动注册次数和点密度实际读取值。pitch=0 也可能尚无人调用。 |
| open、swap、ok、cpu、retire | 分别为成功打开数与尝试数、交换请求、验证通过、CPU 复制和队列退回。画面仍需实机确认。 |
| PLR WDT 与 PLR SpringBoard | 看门狗打开和检查次数不能证明已签到。SpringBoard 的用户栈用其自身 cacheSlide 或主程序基址还原，禁止套用其他机型的地址。 |
