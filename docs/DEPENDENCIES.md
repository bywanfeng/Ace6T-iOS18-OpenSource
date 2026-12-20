# 依赖清单与环境补齐（DEPENDENCIES）

从单份 D74AP 22G100 IPSW 生成双卷、Data、压缩分段及电源 ABI 的独立流程，见
[本地生成工具指南](D74AP-TOOLKIT.md)。其中 `deps.py` 补齐八个固定源仓库、
vendor 头文件与三份 ABI 表；`auxiliary.py` 从固定源归档恢复 Zstd 解码器和 USB
日志源码归档。下表中的历史本地路径仍是构建器读取的位置，不能据此判断都已缺失。
固定参考内核、Mu/EDK2 和原厂板级输入仍须另行准备。

本仓库不 vendor 上游大仓库、Apple IPSW 或高通固件。使用 [`tools/`](../tools/) 下的三个脚本管理与校验依赖：

```bash
python3 -B tools/gen-manifest.py --check   # 校验本地 checkout 与 deps/manifest.json 一致
python3 -B tools/bootstrap-deps.py --turnip-stage2 --dry-run
python3 -B tools/bootstrap-deps.py --turnip-stage2 --apply # 仅拉取缺失的必需开源仓库，不覆盖已有改动
python3 -B tools/check-inputs.py           # 只读核对专有输入、本地工具目录与宿主工具
```

## 1. 开源 Git 依赖（`deps/manifest.json`）

`deps/manifest.json` 锁定了 **51 个本地 checkout**（其中 **31 个构建必需**）及 **4 个 Turnip Stage 2 pin**，合计 55 个不同路径，R57 使用其中 35 个必需项。核心必需仓库：

- **UniXNU 主框架**：`work/ios18/ci` (`137740473de6`)、`work/ios18/nuwa-locked` (`d82fc195e22d`)
- **板级与驱动**：`ArmCpu`、`ArmDTPlatform`、`QcomGeniSpi`、`GopFramebuffer`、`VerifiedRoot`、`XnuPrelink-34c8064`、`AppleKeyStoreState-309cf58`、`SoftwareAES-e060206`、`AdrenoMetal-bfb49d4`、`ArmSmmu4K`、`ShengHidInput`、`DarwinBoot`、`UniXNU-ace6t` (`f40f949963b5`)、`UniXNU-ace6t-ios27` (`a92ee1d81f45`)
- **Apple OSS 参考**：`xnu` (`43a90889846e`)、`IOStorageFamily`、`IOHIDFamily`、`libplatform`、`libdispatch`、`AvailabilityVersions`、`libpthread`、`corecrypto-2023`

> **注意**：`port-full74/build.py` 会断言 pinned 仓库 `git status --porcelain --untracked-files=no` 为空，**切勿**直接修改 `work/board/pinned/*` 中的代码。

## 2. 不可入库的专有 / 本机输入（切勿提交）

需由维护者在本地自行准备并放在对应路径（运行 `tools/check-inputs.py` 可核对 SHA-256）：

| 路径 | 说明 |
|---|---|
| `packages/d74ap/ipsw/22G100/kernelcache.decompressed` | iPhone15,3 D74AP iOS 18.6.2 (`22G100`) 解压 kernelcache |
| `packages/d74ap/ipsw/22G100/043-19426-102.dmg.aea.trustcache` | 22G100 OS trustcache IM4P |
| `packages/d74ap/ipsw/22G100/043-19185-102.dmg.aea.trustcache` | 22G100 Cryptex trustcache IM4P |
| `packages/d74ap/data/{seed.json,template.json,data.dbr}` | 22G100 空 RAM Data 种子与清单 |
| `device/gpu/gen80900_{aqe.fw,gmu.bin,sqe.fw,zap.mbn}` | 从本机 PLR110 提取的 Adreno 829 固件（与 `work/collect.log` 校验） |
| `device/live.dts` | 本机提取的设备树源文件 |
| `work/island/{hid-device,legacy-display}-22G100-d74ap.json` | 22G100 ABI fixture |
| `work/island/fileset-22G100-d74ap-symbols.json` | 22G100 fileset 符号表 |
| `work/hid-path/src` | HID 路由头文件（`TouchRoute.hpp` 等） |
| `work/full74/evidence/pmgr-122817/d74ap.json` | PMGR 22G100 规格 |
| `work/full74/evidence/watchdog-081645/provider.json` | Watchdog provider 规格 |
| `work/full74/evidence/community-log/qcom-usb.tgz` | `QcomXnuUsbDebug` 归档 |
| `work/payload/mtools-4.0.50` | 本地 FAT32 打包 `mtools` |
| `work/full74/uefi/mu` & `work/mu-tools/edk2/BaseTools` | Mu UEFI (`macanPkg`) 工作区与 EDK2 工具 |
| `work/venv` | 项目 Python 虚拟环境 |
| `~/Library/Android/sdk/ndk/{28.2.13676358,30.0.16248370}` | `CLANGPDB`（UEFI）与 `llvm-objcopy` |

## 3. 宿主工具

- macOS Intel (`x86_64`) + Xcode Command Line Tools（`xcrun` / Apple Clang）
- Python `>= 3.11`（**严禁使用 `python -O`**，构建脚本依赖 `assert`）
- `git`、`adb`（仅真机调试/拉图需要，位于 `~/Library/Android/sdk/platform-tools/adb`）
- 环境变量通过 `source env.sh` 加载（均使用相对路径与 `$HOME`，无硬编码用户名）。

## 4. R57 新增的输入

- **系统卷**见 [D74AP 22G100 指南](D74AP-VOLUMES.md)。需要两份原始 APFS、当前批次的压缩归档与传输清单。生成的 `work/island/host/plans.c`、`work/island/driver/PlrVolatileInput.hpp` 及 `work/island/{volumes,data}.json` 与本机批次绑定。仅验证系统卷时不需要完整的内核构建环境。
- **端口工具**使用 `work/ios18/ci` 的独立副本 `port-full74/UniXNU`，其中 devicetree.py 带有 `port-full74/arm-io.patch`。构建检查后在临时副本上叠加 `device/patches/plr-adt.patch`。本地可选的 ADT 测试字段放在忽略的 `work/full74/private/adt-root.toml`，新克隆不需要填写设备序列号。共享配置省略这三项。
- **卷驱动**使用 `work/board/ramroot/host/vendor` 下的 RamBlock、ShengUfs 和 VerifiedRoot 头文件及源码，另需 `work/root-src/zstddeclib.c`、`work/dtc-1.8.1/dtc`、D74AP ABI 参考与本机生成的卷表。Git 清单只核对源仓库提交，无法验证这些派生副本。
- **板级固件**从本机 PLR110 C.11 准备 `device/wifi/` 和 `work/plr110-fw-cache/{adsp,bt,tfa}`。扬声器校准导出基于 [AudioReach graphservices](https://github.com/AudioReach/audioreach-graphservices/tree/fd23d3f6eb060943ba637c819735cfc4f8d47934)。[plr_acdb.py](../port-full74/device/scripts/plr_acdb.py) 会校验源文件与导出文件摘要。不要提交厂商文件。
- **Mu 与固件生成**还读取 `work/{mu-order,mu-high74}/uefi/mu`、`work/mu-high74/inputs`、`work/mu-panel/provider`、`work/full74/vendor/qualcomm`、`work/{plr-cable,fw-link74,fw-d74,uefi-dev}` 的同批模板或产物，以及 C.11 原厂 uefi 和 xbl_config 与实机只读副本。`loader.sh` 会触发再生成，纯审查无需运行。
- **诊断模型**另用本地 C.11 OTA、DTB 与 DTBO 合并结果、`reports/boardcheck.json`、`work/update_metadata_pb2.py`、protobuf 和 [QcomBaseband dd0199c](https://github.com/UniXNU/QcomBaseband/tree/dd0199cf3300764ed52b23f4a47761f91fab21a2) 的 `work/community-research/sources/qcom-baseband-dd0199c` 副本。麦克风核查还读取本地 ODM 的配置。

## 5. Metal 构建与复核范围

[Turnip 说明](TURNIP.md) 列出版本和补丁次序。工具需要 iPhoneOS.sdk、Meson、Ninja、glslangValidator、LLVM、Bison、Rust 1.98.0 与 rust-src。实际路径还包括 `work/turnip/toolchain` 和 NDK 的着色器工具目录。使用 `work/ios18/nuwa` 的 3a90d559 提供 Wi-Fi、QRTR、相机和日志源，旧 `nuwa-locked` 的 d82fc195 仍用于预链接。

`gen-manifest.py --check` 校验 Git HEAD。它不验证补丁内容和本机专有输入。已按记录应用 36 个补丁的 Mesa 工作树会触发 bootstrap 的 dirty 提示，须核对改动后保留，不能自动重置。`check-inputs.py` 覆盖一部分必需输入，末尾的 PATH 工具探测独立于 missing 计数。仅凭两项检查通过无法认定空白机器可以重建整包。
