# 一加 Ace 6T 国行版 · iOS 18 临时启动研究

[当前目标](GOAL.md)是临时启动 D74AP 22G100 到 SpringBoard。见[完整镜像实机记录](work/full74/README.md)及 [Mac 日志窗口](work/full74/Ace6T%20日志.command)。下文保留早期方案和诊断阶段的记录。

**目标仍在进行中。** 在这台 PLR110、SM8845、16 GB 手机上原生临时启动 iOS 18，实际进入 SpringBoard，验证显示与触控，随后重启回原 ColorOS 并保留数据。蜂窝网络与 Apple ID 登录分别保留为后续实机目标。

当前主线在 [port](port/README.md)。UniXNU 已将内核补丁、ArmCpu、ArmDTPlatform、三卷与触控链接进同一份 arm64e 可执行内核。[本机核验](port/native.json)确认没有未定义符号。[严格预链接](port/collection.json)已生成含 31 个 Mach-O 成员的内核集合，所选扩展未解析引用和补位函数均为零。[加载器主机检查](port/loader.json)通过。[架构核验](port/abi/results.json)记录了 22G100 的三个启动程序。手机尚未启动 iOS。此轮增加了 [固件交接和真实卷包回放](work/fw-next/README.md)、[启动前 APFS 挂载代码](port/device/patches/xnu/plr-mount-group.patch)和[屏幕输出接口](port/device/package/PlrDisplay.cpp)。[检查日志](port/check.log)中的挂载和触控结果来自模拟环境。

[实机入口记录](work/mu-board/out/entry/roundtrip.json)确认手机执行过自制 ARM64 入口，并回到原厂 ColorOS A 槽。上轮按要求擦除的 efisp 已[完整恢复](work/mu-board/out/entry/restore-efisp.json)，重启后 3 MiB 读回与两份原机备份一致。未逐项核验用户文件。[Mu 已在真机到达 DXE 阶段 6](work/mu-pass/README.md)。[XNU 早期入口](work/mu-xnu/README.md)于 2026-12-17 04:03 JST 在真机执行，建好页表后返回了 C.11 A 槽。[同一轮的五项摘要和解锁复查均通过](work/mu-xnu/out/54d9b76ab7803a21/accepted.json)。[此后实机开启地址转换并到达 arm_init](work/mu-mmu/README.md)。尚未进入 iOS 用户态。

## 先看这五项

| 要核对的内容 | 当前结果 | 证据 |
|---|---|---|
| 设备与备份 | 31 份输入逐项核验，efisp 两份各 3 MiB。现场 abl 和 init_boot 与原厂不同 | [现场与原厂比较](reports/PLR110-C11.md) · [无线复核](reports/wireless-recheck.json) · [备份](backups/PLR110_C11_20261216-120658/) |
| 系统包 | C.11 完整 OTA 和 iPhone14,3 / D64AP 的 18.6.2 / 22G100 均已校验。两个包只经物理 en0 直连下载 | [OTA 验签](reports/coloros.json) · [供体核验](reports/ios18.json) · [绑定实现](scripts/net.py) · [OTA 日志](work/coloros-net.log) · [Apple 日志](work/ipsw-net.log) |
| 易失存储 | 两套双根盘均通过全量回读。第 15 档减少约 268.12 MiB，连同种子共 8,596,356,613 字节，以 4 MiB 为单次上限在 Mac 重放 | [内存预算](reports/MEMORY.md) · [接收实测](reports/staging-compact.json) · [临时 Data](work/data-seed/README.md) |
| 内核和硬件 | 主线集成内核已链接。早期 4 KiB 对照的 1,041 个输入保留作比较。供体 HID 签名 207/207 一致，旧版显示原型后 94 槽不匹配 | [内核构建](work/xnu-build/REPORT.md) · [重复构建](work/xnu-build/build/compare.json) · [显示和触控](work/display-abi/README.md) |
| 启动与回退 | [Mu 主镜像](work/mu-board/out/mu/boot.json)已内置 DarwinBoot。另有独立的 [DXE 回传镜像](work/mu-pass/README.md) 和[原厂调度对照](work/mu-order/README.md)。 | [真机入口](work/mu-board/out/entry/roundtrip.json) · [恢复证据](work/mu-board/out/entry/restore-efisp.json) · [仿真](work/mu-exec/PERIPHERALS.md) |

## 本机复核

[当前主线核验](port/check.sh)可以在项目根目录运行 `bash port/check.sh`，会更新派生报告。执行前请看 [UniXNU 构建结果](port/README.md)。下列只读命令仍针对早期基线。

在原有的 Intel Mac 工作区运行。脚本由 macOS sandbox-exec 限制网络和文件写入，不调用 ADB 或 fastboot。快速检查核对已保存的结果与关键哈希。完整检查还会重新散列两个完整包、内核、原始卷、两套分段数据及临时 Data。它不会重新编译或重做实机采集。

```sh
cd $PROJECT_ROOT/
bash scripts/check-offline.sh
bash scripts/check-offline.sh --full
```

[最近的完整检查记录](work/full-offline.log)只说明离线证据通过。[复现步骤](reports/REBUILD.md)列出需要更新构建产物的命令。项目含手机标识、设备相关镜像和私有固件，保存在本机权限受限目录。请勿公开整个工作区。

## 哪些结果最接近目标

- 选择 iOS 18.6.2 基于可复核的供体、公开源码和设备适配记录。Apple 内核缓存解压后含 244 个 fileset 条目，版本为 XNU 11417.140.69。现有内核缓存不能直接交给目前的 DarwinBoot。下载的供体保持原样。
- [板级对照](reports/boardcheck.json)和[身份比对](reports/identity-check.json)使用实际 vendor_boot 的第 4 个底树和 dtbo 的第 0 个覆盖树。[CPU 观察](reports/cpu.json)显示 8 核均报告 paca、pacg、bti。Android 用户态特征不能证明内核级实现或 Apple 专用平台接口可用。[当前设备配置](port/device/board.toml)导出 intc 和 plr-touch，原始[对照示例](src/plr110/board.toml)只导出中断控制器。
- [存储接口证据](reports/storage-abi.json)将 IOStorageFamily-323 对照对象与 22G100 比较。两个候选表的 190 个方法签名一致，14 个纯虚槽的共同目标唯一确定抽象基类。两款驱动按 4 KiB 配置分别复核 190 个签名。尚未完成二进制绑定、加载和挂载。
- [只读根盘](src/iokit/PlrReadOnly.cpp)采用已签名的核验表、4 KiB 页校验与独立解码工作区。两盘共 12,373,196,800 个原始字节，两个压缩级别各全读一次并与原始 DMG 比对。首版另测 6,144 次六线程并发读。[接收器](src/staging/PlrReceive.hpp)在主机上拒绝了重复、截断、错误校验等输入，仍缺实际 USB 与受保护内存的交接。
- [临时 Data 驱动](work/data-seed/driver/PlrVolatileData.cpp)从 22G100 的模板导入 2 GiB 逻辑盘，原厂 41 个文件保留权限、属主及内容。该种子未带用户账户。完整预留仍为驱动默认值，256 和 512 MiB 为显式稀疏池测试选项。APFS role 为 0，尚未配对系统卷。启动迁移、用户态服务和真实峰值未知。
- [触控协议](work/xnu-build/build/spi/summary.json)用 S3910 和 GENI SPI 的寄存器模型测试。屏幕按现场 1272×2800、供体 1284×2778 试验。模拟缩放在两档行跨度均通过，配套坐标转换的最大误差为 2 像素。采用不同显示与触控变换时可达 12 像素。无实体屏幕、GPU、触控中断或 SpringBoard 证据。

## 早期对照构建的内核缺口

BCM2837 是沿用 UniXNU 的 4 KiB 构建对照名称，目标仍是 PLR110。各配置的缺口需分别计算。表中引用均由真正的链接器报告。

| 对照组 | 观测 | 证据 |
|---|---|---|
| DEVELOPMENT，平台、双根盘、Data、SPI 与 S3910 | 1,041 个输入，两次代码节 9,327,152 字节一致。路径和编译时间导致完整哈希不同。严格链接仍缺 228 项 | [组合结果](work/xnu-build/build/integration/summary.json) |
| RELEASE 原始对照 | 952 个常规组件中 948 个编译通过。四个失败项与 DEVELOPMENT 相同。191 项对象引用、154 项仅由导出清单要求 | [独立对照](work/xnu-build/build/release-trial/REPORT.md) |
| RELEASE 额外诊断，含原版 pmap 与第 15 档三卷 | 仅为缺失接口增加编译声明，不提供空实现。严格链接仍缺 71 项对象引用和 149 项导出要求。加入三卷没有新增缺口 | [三卷结果](reports/storage-4k-compact-release.json) · [严格链接原始输出](builds/iokit/bcm4k-compact-release/three.strict.log) |
| 其他对照 | VMAPPLE 仅用于定位源码依赖，不能与 PLR110 构建混合。T8112 同理 | [编译差异](reports/closure.json) · [VMAPPLE 差异](builds/closure/VMAPPLE/delta.json) |

[缺口清单](reports/link-ledger.json)追踪了 71 个对象引用。两个独立参考配置中，status 有 26 个同名定义，vm_shared_region 有 28 个，vm_shared_region_pager 有 9 个。名称相同只用于定位源码。当时的 sysctl 编译失败，现主线已编过。另 8 项涉及缓存、地址转换、指针认证和平台支持。[诊断头](src/diagnostic-headers/arm64/ppl/)是按公开调用点推断的原型，ABI 尚未确认。处理这些依赖时维持真实校验和链接错误，不把对照机型对象移入板级构建。

## 接着要解决什么

1. 实测供体映射调用、EL1 指针认证、4 KiB 分页和 16 KiB 修正链。
2. 沿用已在手机验证的 96 MiB 镜像内窗口，开启 XNU 地址转换并核对首次进入 arm_init。核实本轮设备树、CPU 和 DMA 状态，确认高位内存的可用范围。当前默认实际授予 0 字节。[整包仿真](work/mu-exec/HIGH.md)只在模拟授权下分配过 4 GiB 内核窗口。
3. [三卷内容和 IOKit 回放](work/volume-owner/content/out/entry-c29c8a189cf6-accepted.json)已覆盖同轮 40 段数据，主机解析的 8 个文件与原版一致。验证真实 USB 设备模式、三卷的 38 段输入与 2 个写入工作区、缓存交接和 [XNU 资源持有者](work/volume-owner/board/README.md)，再核验 APFS 挂载与首次迁移。
4. 验证面板正使用的地址、行跨度和刷新方式，交接控制器时钟、电源和 GPIO 55。单独验收真实的合成画面和触控。
5. 完成写入和回退核查后再确认实机风险与授权。没有确认前保持现有 ColorOS。最终必须拿到真实桌面、显示、触控、重启和数据保留的独立证据。

## 资料索引

[初始交接说明](work/Ace6T-Mac/HANDOFF.md)为输入资料。早期的[板级调研](work/board/report.md)、[供体与补丁比较](work/ios18/report.md)、[加载器研究](work/ram/report.md)和[根盘原型](work/board/ramroot/host/README.md)记录各自当时的状态。有关包是否已读取、是否有真实 Data、是否能编译的结论，以本页及最新机器记录为准。

主要参考为 [UniXNU](https://github.com/UniXNU/UniXNU/tree/137740473de6ce9026484f69eb3c5d1703cf77ee)、[Ace 6T 板级源码](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/tree/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c)、[nuwa 的 22G100 资料](https://github.com/pubglite55/UniXNU-nuwa/tree/d82fc195e22df547770e56ae16648db91c1be429)、[ios-macan](https://github.com/hxfuxyy/ios-macan/tree/bf6106be492670acd05fac0ee7b7d037a48eafd9)、[Apple XNU](https://github.com/apple-oss-distributions/xnu/tree/43a90889846e00bfb5cf1d255cdc0a701a1e05a4) 与 [IOStorageFamily](https://github.com/apple-oss-distributions/IOStorageFamily/tree/1b96f8f04b9dff4dc0277ac43625bf694e62c5aa)。原项目许可证随源码保留。

[原始示例入口](work/unixnu-entry/README.md)记录了零补丁的历史基线。当前主线使用 [UniXNU 设备补丁系列](port/device/patches/xnu/series)与[构建入口](port/build.py)。
