# R58 蜂窝桥接与 D74 22G100 兼容性

**离线结果**　D74 上的 libIOABP 调用形式能与两份 Coachz 声明对上。当前 PLR110 原生内核无法直接链接本轮任何一个完整的候选桥。未接触手机或 SIM，未发送基带请求，未发布服务。读卡、双卡、短码、IMS、通话均未实机验证。

## 实际测到的接口

[检查工具](../tools/check-plr-bridge.py) 从本机 iPhone15,3 的 OS、SystemOS 原始镜像只读解析 APFS。22G100 dyld 主缓存 UUID 为 `f4396c50-3779-3662-affa-0d6fa3e22fd5`。工具核对各分片 UUID，用 macOS 的 LZBITMAP 解码器读取压缩的导出表。只针对已校验的 libIOABP 指令段，核对其指向 IOKit 公共 API 的直接调用、选择器和参数个数。更换系统构建须重新核对。

- 两个 CommCenter 启动项使用相同 Label 和程序，`baseband` 设备树条件方向相反。CommCenter 依赖 AppleBasebandManager 和 AppleBasebandServices。能被看门狗轮询无法区分这两个角色。[R57 蜂窝检查](R57-CELLULAR.md) 可针对单份启动归档检查实际启动参数。
- libBasebandManager 依赖 libPCITransport，后者依赖 libIOABP。原厂 AppleBasebandPCIInterface 与 AppleBasebandPCIControl 的 IOServiceOpen 类型均为 0。两组共 20 处方法调用，另 2 处打开服务。11 处异步调用的引用长度均为 3 个字。
- 对照 [Qcom 声明](https://github.com/UniXNU/QcomBaseband/blob/22109ca67af785d751fa671517085ed6903aa885/baseband/coachz_bb_channels.h) 与 [Fuxi 声明](https://github.com/ljhhkx529/QcomBaseband/blob/919ac5df06e4b7ac921d0f834c1a0853b2b160c7/drivers/QcomBaseband/baseband/coachz_bb_channels.h)，头文件注释以 21H461 为准。22G100 的 17 个选择器、输入标量个数及是否可异步均匹配。libPCITransport 中能找到两表列出的 18 个通道名。尚未验证通道编号、完成回调输出、实际沙盒放行、命令语义与时序。

| 用户客户端 | 选择器顺序 | 每项输入标量个数 | 同步调用 | 异步调用 |
|---|---|---|---|---|
| PCIInterface | 0–12 | 1, 0, 2, 2, 2, 1, 1, 1, 3, 3, 1, 1, 1 | 0–5 | 2–4, 6–12 |
| PCIControl | 0–3 | 1, 0, 3, 4 | 0, 1, 3 | 2 |

在原厂内核集合 243 项中，有 AppleBasebandM20、AppleBasebandPCI、AppleBasebandPCIMAVControl、AppleBasebandPCIMAVPDP。对照的 R57 集合 31 项均无 Baseband 名称。集合名检查不能排除其他内置类。移植还需 MPSS 上的传输、服务发现及相应板级回调。

## 真实 XNU 配方的隔离链接

对照 R57 的原生内核 SHA-256 `b75efeccbd1dea925a382439fc880b3801e49d4f96afc83c4bd8fcd284eda15a`、PlrTouch 归档 `7ac5c01ffa250e78e7a9098b2c9f8bd2f259b908e94183c0e3d3bcd39f365493`。复用 PlrBattery.cpp 对应的 arm64e iOS 18.6.0 编译记录，按内核约束加 `-mgeneral-regs-only` 和各候选头文件路径。编译、链接都在禁止联网和限制写入的独立沙箱中运行。全程未补桩、未启用动态查找。每个可编译对象单独加入原生内核静态链接，避免多个同名用户客户端混入。

基线复用构建目录的 .LDFLAGS、link.filelist、四个额外对象和 linkarchives，得到 26,947,104 字节、82,276 个不同符号名、0 个未定义引用。尺寸及名称集合与目标相同。重链的指令段有 6 个 32 位字不同，数量与原构建记录的链接后预处理项数一致。未验证逐项原因，未产生与最终内核字节相同的文件。输出仅用于链接诊断，检查结束即清理。

| 来源及许可证 | 22G100 隔离结果 | 主要缺口 |
|---|---|---|
| [UniXNU/QcomBaseband 22109ca6](https://github.com/UniXNU/QcomBaseband/tree/22109ca67af785d751fa671517085ed6903aa885) | 283 个导入名，2 条编译警告 | 实际链接缺 `coachz_modem_data_send`、`coachz_modem_data_receiver` 和 `coachz_modem_data_kick`。最后一个虽声明为 weak，当前静态链接仍报错。 |
| [Fuxi 919ac5df](https://github.com/ljhhkx529/QcomBaseband/tree/919ac5df06e4b7ac921d0f834c1a0853b2b160c7/drivers/QcomBaseband) | 277 个导入名，4 条编译警告 | 缺 send 与 receiver。configure 的发包回调返回 int，Qcom 版为 void，同名 C 符号不能验证签名。 |
| [Sdx70 d9af5fa6](https://github.com/UniXNU/QcomSdx70Baseband/tree/d9af5fa67daa0610aaed5bac454368c83d170ce0) 和 [Xigua 4f4f083a](https://github.com/breezeczz/unixnu-xigua/tree/4f4f083a2cd264c439ff4043e82aeb847ab0107b/kernel/modem) | WDS 目录各 27 件，同名且 17 件内容相同，10 件不同。两份桥及 MPSS owner 均不能单编 | 桥首缺 coachz_bb_qmux.h。补充 Qcom 头后首缺 CommCenterWireObservation.inc。两者还引用未随包提供的 CommCenterChipInformation.h。owner 首缺 MainlineStartup.h。尚未验证其余依赖。 |
| [Pong 817a2854](https://github.com/Chengdong-Yu/pong-baseband/tree/817a2854bec6dad7a70ad6456dac1ad3274ca345) 配 Qcom 头 | 276 个导入名，8 条编译警告 | 缺 Pong 的 QRTR 发送、删除客户端、电源、就绪、数据端口申请及状态 6 个符号。[22G100 校验头](https://github.com/Chengdong-Yu/pong-baseband/blob/817a2854bec6dad7a70ad6456dac1ad3274ca345/PongBaseband22G100.h) 在此版服务翻译单元中未直接接入，不能据文件存在认定覆盖。 |

Qcom 和 Fuxi 的 `___ubsan_handle_add_overflow_minimal` 在本内核的局部符号表中存在，静态重链可解析。弱引用附带的 ptrauth 名称也不能按第二个板级回调计数。

Qcom、Fuxi 的 Coachz 源标为 BSD-2-Clause，归属 Trogdor-ipadOS contributors。Qcom 的 NAS、IMS 辅助头另标 BSD-2-Clause-Patent。Sdx70 和 Xigua 根许可证为 BSD-2-Clause-Patent，其 Coachz 翻译单元保留 BSD-2-Clause。Pong 根许可证为 BSD-2-Clause-Patent，服务及校验头标 BSD-2-Clause，另有 LICENSE.tqftpserv。这里只记录依赖与兼容性结果，不随工具分发上游源码、固件、个人数据或 Apple 二进制。

## 双卡、通话与误报

- [Qcom 双卡代码](https://github.com/UniXNU/QcomBaseband/blob/22109ca67af785d751fa671517085ed6903aa885/baseband/coachz_bb_data.h#L359-L389) 区分两个卡槽，只有第二槽有卡时也可产生服务状态字段。该逻辑由桥在本地组装，不能作为独立的 UIM 卡状态证据。Fuxi 默认关闭 eSIM 分支，有物理 SIM 查询和 SSCTL 回路，其激活辅助函数与 Qcom 双槽实现不同。不得将单槽结果复制到第二槽。
- Sdx70、Xigua 针对 SM8550。二者有控制上下文位宽等差异，Sdx70 使用 64 位毫秒计时。Qcom 的 SC7180 IPA v4.2 与 Pong 的 SM8475 IPA v5.1 均不能直接套用到 PLR110。即使 SM8550 数据路径也标称 IPA v5.5，DMA、IPA 所有权、GSI、复位和电源仍须本板验证。
- [Qcom 通道应答](https://github.com/UniXNU/QcomBaseband/blob/22109ca67af785d751fa671517085ed6903aa885/baseband/coachz_baseband.cpp#L1006-L1028) 会接收并丢弃镜像，9/10 的共享映射可空应答，11 的时间事件不产生通知，8 号时间同步未支持。QMI 本地应答、激活指示和网络名称显示都可能导致误判。
- [IMS 辅助头](https://github.com/UniXNU/QcomBaseband/blob/22109ca67af785d751fa671517085ed6903aa885/baseband/qcom_nas_ims_pref.h#L1-L17) 的核验对象为 iOS 27。[桥端逻辑](https://github.com/UniXNU/QcomBaseband/blob/22109ca67af785d751fa671517085ed6903aa885/baseband/coachz_baseband.cpp#L404-L428) 可在本地返回偏好、更新结果或 UAC 允许。不能据此宣称 IMS 注册和语音成功。D74 的 BasebandVoice.driver 依赖 libWirelessAudioIPC，后者依赖 libPCITransport。宜保留原生插件可见性。其自身还含不支持及已存在 I2S 设备时拒绝发布的诊断文本。
- 后续证据按层分开。先确认 MPSS 的真实状态、正确端点和服务增删，再核验成功且事务匹配的 UIM 结果、两槽状态及拔插清理。短码、数据收发、IMS 注册、正常授权通话与双向音频分别取证。禁止记录号码、卡内容或身份值。

## 复核

macOS、Xcode、Python 3.11+。两个 D74 原始镜像按[系统卷说明](D74AP-VOLUMES.md)准备。第一条仅需这两卷与仓库脚本。完整检查还需要已完成、可信且静止的本地内核构建及原厂 kernelcache.decompressed。检查脚本不下载依赖。

从上表固定的五个 GitHub 提交取得各自仓库的完整 codeload tar.gz，保留 GitHub 的提交注释与根目录。放在本机 `work/r58-scratch/bridge/sources/`，按顺序命名为 `qcom.tgz`、`fuxi.tgz`、`sdx.tgz`、`xigua.tgz`、`pong.tgz`。也可通过 `--sources` 指定其他目录。工具先校验完整提交 ID 与选定源文件的路径和内容摘要，仅提取编译所需类型的普通文件。

```sh
python3 -B tools/check-plr-bridge.py --apple-only
python3 -B tools/check-plr-bridge.py
python3 -B tools/check-plr-bridge.py --require-link
```

默认退出 0 表示审查已执行。加入 `--require-link` 后至少一条桥必须真正链接，R57 对照组预期退出 1，`linked_bridges` 为空。上述两种运行结果都不会设置实机成功标志。
