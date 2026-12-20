# Ace6T-iOS18

面向一加 Ace 6T（PLR110 / SM8845 / Adreno 829）的 UniXNU 移植研究，目标为 D74AP iOS 18.6.2（22G100），使用 RAM 临时引导。

当前公开源码整理自已归档的 R66。最近实机记录为 R62，R66 只有离线验证。Wi-Fi 曾完成一次关联和取址，但外网访问、列表稳定性仍未通过验收。双扬声器播放与麦克风链路仍有未实现部分，音频保持静音。GPU、触控、键盘、设置图标等也存在已记录故障。

这是研发中的源码项目。完整状态见 [R62 实机记录](docs/R62-DEVICE.md)、[R66 结果](docs/R66-RESULTS.md)和[网络记录](docs/R66-NET.md)。旧轮次文档只代表其对应版本。

## 代码来源与致谢

本项目基于社区已有实现进行板级与 iOS 18 ABI 适配。以下列出来源及对应位置，完整固定版本见 [依赖清单](deps/manifest.json)，许可证及改编范围见 [第三方声明](THIRD_PARTY_NOTICES.md)。同一上游有多个固定版本，分别服务不同构建路径，不能互换。

| 上游与固定版本 | 本项目使用位置 | 采用方式 |
| --- | --- | --- |
| [UniXNU / UniXNU · 13774047](https://github.com/UniXNU/UniXNU/tree/137740473de6ce9026484f69eb3c5d1703cf77ee) | `port-full74/`、`work/full74/` 的构建与 RAM 引导集成 | 外部依赖与构建适配 |
| [zhangxucheng018 / UniXNU-ace6t · f40f9499](https://github.com/zhangxucheng018/UniXNU-ace6t/tree/f40f949963b5e7e9f4622ce301a36cda573add6f) | `port-full74/device/scripts/plr_a829.py` 与 GPU/CPU 板级集成 | A829 GMU/SMMU 及 IPI 实现的适配来源 |
| [zhangxucheng018 / UniXNU-ace6t-ios27 · a92ee1d8](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/tree/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c) | `PlrA829UserClient.cpp`、`NativeAdrenoABI.h`、触控及 `plr_peripherals.py` | 从同机型代码改编到 22G100，保留原始通知 |
| [pubglite55 / UniXNU-nuwa · 3a90d559](https://github.com/pubglite55/UniXNU-nuwa/tree/3a90d559b9b390a7382b094af158eec246d3623c) | `device/patches/xnu/`、`device/patches/adrenometal/`，Wi-Fi、QRTR、日志适配器 | 补丁改编和外部依赖，另有旧版 union 来源 d82fc195 |
| [UniXNU / AdrenoMetal · bfb49d4e](https://github.com/UniXNU/AdrenoMetal/tree/bfb49d4e7230e03898a51dea0d51c2ba79e69645) | `port-full74/device/patches/adrenometal/` | 插件外部依赖及局部补丁，MIT 通知随仓库保留 |
| [UniXNU / GopFramebuffer · 96c18349](https://github.com/UniXNU/GopFramebuffer/tree/96c183498769aadd9af774ee71588570afb9b5e3) | `plr_legacy.py`、`PlrGop22G100.patch` 等显示适配 | 外部源码暂存后应用补丁 |
| [Chengdong-Yu / pong-baseband · 817a2854](https://github.com/Chengdong-Yu/pong-baseband/tree/817a2854bec6dad7a70ad6456dac1ad3274ca345) | `plr_mpss_pong.py`、`PlrMpssPong.hpp` | 暂存 QRTR 源码及协议适配，原版 ABM 未安装；[许可证](docs/R59-Pong-LICENSE.txt) |
| [AudioReach / audioreach-graphservices · fd23d3f6](https://github.com/AudioReach/audioreach-graphservices/tree/fd23d3f6eb060943ba637c819735cfc4f8d47934) | 本地音频校准导出流程 | 工具依赖，厂商校准数据不分发 |
| UniXNU 的 ArmCpu、ArmSmmu4K、DarwinBoot、VerifiedRoot、ShengHidInput 等 | CPU、中断、内存、引导与 HID 构建依赖 | 各自仓库与版本逐项列于[来源索引](docs/SOURCES.md) |
| Apple 开源组件、Mesa / metal2vulkan | XNU / IOKit 与 Turnip 构建 | 按原许可证从上游获取，具体路径与版本见依赖清单 |

表中 `Plr*.cpp` 等简称均位于 `port-full74/device/package/`，脚本位于 `port-full74/device/scripts/`。版权属于各自作者，本项目的根许可证不覆盖第三方的独立许可条件。社区参考项目在其他硬件上的报告，不作为 PLR110 实机成功证据。

## 仅审阅源码

需要 Python 3.11+，以下两项不连接设备、不编译驱动。

```sh
python3 -B tools/tests/r57/test-source.py
python3 -B tools/tests/r57/test-watch.py
```

它们是历史源码与回放检查，不表示当前功能通过。R66 的 112 项源文件摘要另见 `docs/R66-checks.json`。

完整构建依赖 macOS、Xcode 命令行工具和合法取得的本地输入，参见[依赖说明](docs/DEPENDENCIES.md)与[系统卷指南](docs/D74AP-VOLUMES.md)。本仓库不提供 Apple 系统、厂商固件、校准数据、密钥、设备备份或原始日志。不含供用户直接刷写的成品镜像。

## 参与开发

请阅读 [CONTRIBUTING.md](CONTRIBUTING.md)。问题报告注明源码版本和可复现步骤，分别说明离线结果和设备现象。安全问题参见 [SECURITY.md](SECURITY.md)。

本项目维护的原创代码采用 [BSD-2-Clause-Patent](LICENSE)，单文件的独立许可证优先。开源整理保留真实提交顺序和日期，将维护者的本机邮箱换为 GitHub 隐私邮箱，旧对话交接档案保存在私有研发仓库。详见[公开整理记录](docs/OPEN-SOURCE.md)。
