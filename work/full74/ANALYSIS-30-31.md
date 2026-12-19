# 第 30 轮关联故障与下一次合并测试

2026-12-18，PLR110，iOS 18.6.2 D74AP 22G100。对照[第 30 轮实发镜像](out/501d5638434915bd/boot.json)与[第 31 轮候选](out/a6743d425ebfd8a2/boot.json)。本文记录调查与建议，未改动两份镜像。

## 两个需要分别解释的退出

[首张照片局部](evidence/watchdog-065801/top-zoom.jpg)显示 SpringBoard PID 193 的退出请求为信号 5。接下来触发内核 panic 的任务为 watchdogd PID 199。后者的断点读数和原版程序中查找 IOWatchdog 失败的分支相符，具体推算和限制见[第 30 轮记录](REVIEW-065801.md)。第 31 轮已接入看门狗服务与首次信号退出记录，尚无实机结果。没有 SpringBoard 的首次用户态 PC，不能把两个进程的退出归为同一原因。

## 最高优先级的独立缺口

1. **主显示器发现。** 两份 boot.img 的 Apple 设备树均位于文件偏移 `0x917c00`，长 19,652 字节。`/chosen/display-scale` 为 3，`/arm-io` 下仅有 intc 与 plr-touch。运行时的 [PlrScanout](out/a6743d425ebfd8a2/source/device/package/PlrScanout.cpp#L71) 和 [startLegacy](out/a6743d425ebfd8a2/source/device/package/PlrLegacyStart.cpp#L51) 在 IOService 平面注册，没有将这个显示提供者加入 IODeviceTree 平面的 /arm-io。22G100 的 IOMobileFramebuffer 在此枚举显示器。若可见数量为 0，就会跳过这段启动匹配线程的逻辑。
2. **屏幕参数。** [原始 D74AP 设备树](../island/dtree.json)的 arm-io/disp0 提供 device_type=display-subsystem 及 dot-pitch=460。当前两份镜像的设备树都没有 dot-pitch，板端也未给显示提供者设置该属性。[实际生成的驱动](../../port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree/build/plr-touch/NativeLegacyDisplay.cpp#L1793)的 getDotPitch 从提供者读取 4 字节 OSData，缺少时返回 kIOReturnNotFound。[接口表](../island/legacy-display-22G100-d74ap.json#L1487)对应第 188 槽。MobileGestalt 的屏幕类型识别明确匹配 1290 × 2796、3 倍、460 这一组数。

建议按 [Nuwa 的现成注册流程](../ios18/nuwa-locked/package/LegacyDisplayProbe.cpp#L746)在真实显存租约有效后、显示驱动探测前，把同一个 PlrScanout 挂到 IODeviceTree 的 /arm-io/disp0。只在设备树平面用 disp0，保留 IOService 平面的 plr-scanout 原名及独占关系。写入含终止零的 device_type 和小端 32 位 dot-pitch，失败或停止时对称撤下。460 描述供体逻辑屏幕，物理扫描仍为 1272 × 2800，行距 5088。保留[原坐标变换](out/a6743d425ebfd8a2/source/device/package/PlrDisplay.hpp#L5)。不要复制 Apple 硬件地址、时钟、兼容串或不受支持的显示能力。

[旧版先例](../ios18/nuwa-locked/package/LegacyDisplayProbe.cpp#L773)中额外的显示子服务曾影响发现。当前 PlrFramePort 负责独占交接，直接删掉会使 [ready 条件](out/a6743d425ebfd8a2/source/device/package/PlrLegacyStart.cpp#L58)失败。先保留它。若已注册却持续没有客户端打开，再核对枚举结果，确认冲突后才分离呈现端。

## 22G100 定位依据

地址均从 D74AP 的 SystemOS 共享缓存读取，未加运行时偏移。可用[原有读取器](evidence/init-173749/cache22.py)对照。以下是程序中存在的位置，未从照片观察到这些地址。

| 系统组件 | 位置 | 含义 |
|---|---|---|
| IOMobileFramebuffer，.17，UUID 73ee122c-f3bb-3590-9b0c-d943ed2b5a19 | 0x1ba826834–0x1ba8269a0，0x1ba826b18–0x1ba826b60，0x1ba826dac–0x1ba826de4 | 读取 /arm-io 子项的 device_type，比较显示数量，满足条件后启动线程并注册 IOMobileFramebuffer 的 IOServiceFirstMatch 通知。两份设备树也未使用外屏或虚拟 GPU 的替代分支。 |
| libMobileGestalt，.09，UUID 21b225d3-4a7c-3da2-ab58-3eacee682f99 | 0x19e0945a8、0x19e09489c、0x19e094bcc、0x19e094f90 | 分别读取 chosen 缩放、主屏、尺寸和点密度。主屏查找失败的分支会将宽高置为 -1。 |
| 同上 | 0x19e094a44–0x19e094a58 → 0x19e094f00 | 宽、高、缩放与点密度组合为 0x50a0aec0301cc，精确匹配时屏幕类型为 0x1f。缺失时不能据此判定 SpringBoard 一定崩溃。 |
| FrontBoardServices，.09，UUID 1d4f7bf8-ca62-3218-a074-9187a2d191ae | 基址 0x19d0ec000，0x19d0f627c–0x19d0f62f8，0x19d0f63fc | FBSDisplayMode 检查尺寸、缩放、刷新率及模式枚举。严格失败分支可进入 BRK #0，镜像内偏移 0xa3fc。 |

若下一轮 SpringBoard 栈首 PC 来自共享缓存，先减该进程的 cacheSlide。若结果是 0x19d0f63fc 并与调用栈吻合，可定位到模式校验，具体哪个字段无效仍需结合显示回执。若落入其他框架，按实际地址转查。不要套用 [Venus 的 21H461 旧偏移](https://github.com/Sulee7z/UniXNU-venus/blob/9b1402a99d9ee37d8aa4a980eceff18a4c993e02/SHENG-CHAIN-010-RESULT.md#L15-L38)。[E5 的缩放对照](https://github.com/Enceka/UniXNU-e5/blob/4643951c8de27ee0a8f4291db4acdca7a46186b7/docs/logs/display-scale-round96.json#L47-L51)里 liveactivitiesd 仍有独立异常。

## 同一次测试怎样留下足够证据

- 复用 [DisplayCounters](out/a6743d425ebfd8a2/source/device/package/PlrLegacySupport.cpp#L14)，在[现有退出摘要](out/a6743d425ebfd8a2/source/device/patches/xnu/plr-service-exit.patch#L103)中加一行显示节点挂接、驱动注册、客户端打开、首个拒绝原因、提交、退队。另记 getDotPitch 实际返回值。成功提交只说明 CPU 复制完成。
- [首帧前暂停文字输出](out/a6743d425ebfd8a2/source/device/package/PlrDisplayOwner.cpp#L135)后，常规 printf 有可能无法显示。正常运行不抢屏。仅在终止路径且能确认不再有写入时，将已保存摘要送到可见的紧急输出。若没有 panic，在同一关键服务重复退出时限次重显首份摘要，避免首个断点被后续日志冲掉。
- 若注册前失败，先看具体阶段及返回值。若已打开却无提交，看显示请求尺寸、像素格式、层数及拒绝码。若已提交、退队仍无可见画面，再转查扫描输出。看门狗的 stage、opens、last 与显示计数分开记录，打开客户端不能证明进程持续签到。

## 分开处理的附属问题

- **AppOS 缺卷。** [原包清单](../island/early.plist#L2235)有 16 MiB 的 043-18958-102.dmg、[信任缓存](../island/early.plist#L2339)与[根哈希](../island/early.plist#L2443)。卷内含 usr/libexec/webbookmarksd。当前[系统卷配置](../../port-full74/resolved.json#L246)和[三卷挂载](out/a6743d425ebfd8a2/source/device/patches/xnu/plr-mount-group.patch#L113)未提供 AppOS。建议单独接入同版只读 Cryptex，核对原配信任材料及个性化要求，使 /System/Cryptexes/App 经原链接解析至 /private/preboot/Cryptexes/App。验证原服务能执行，保持原有安全检查。[SpringBoard 直接链接的四个库](../island/donor.json#L333)均已在[共享缓存找到](../island/donor.json#L433)，不能用缺少此守护进程解释信号 5。
- **触控缺资源提供者。** [第 25 轮](out/3db8c15fd4a69f84/panel.json)已报 no SPI lease。[当前驱动](out/a6743d425ebfd8a2/source/device/package/PlrSpiProvider.cpp#L173)请求 v3 资源，但本次构建的板级代码里未找到响应者或主动发布者。[触控线程](out/a6743d425ebfd8a2/source/device/package/PlrTouchTransport.cpp#L118)约 30 秒后停止等待。按[本机 C.11 对照](../mu-panel/spi4/reuse/README.md#L12)先接 SPI4 的供电、时钟、引脚和中断，再按实读 FIFO 状态使用现有 GENI 或 GPI 路径。用 S3910 第一份有效报点与 HID 事件验证，不阻塞显示启动。
- **暂不作为根因。** [第 30 轮照片](logs/panel/IMG_20261218_065801.jpg)上的 Too many corpses 来自 XNU 的 proc_prepareexit 在进程崩溃后尝试保存现场的失败分支。core error 2 发生于 watchdogd 退出后。AudioConverterService 的 idle demotion 只表明优先级变化。这些行没有证明内存耗尽或音频服务阻止桌面启动。
