# 依赖清单与环境补齐（DEPENDENCIES）

本仓库不 vendor 上游大仓库、Apple IPSW 或高通固件。使用 [`tools/`](../tools/) 下的三个脚本管理与校验依赖：

```bash
python3 -B tools/gen-manifest.py --check   # 校验本地 checkout 与 deps/manifest.json 一致
python3 -B tools/bootstrap-deps.py --dry-run
python3 -B tools/bootstrap-deps.py --apply # 仅拉取缺失的必需开源仓库，不覆盖已有改动
python3 -B tools/check-inputs.py           # 只读核对专有输入、本地工具目录与宿主工具
```

## 1. 开源 Git 依赖（`deps/manifest.json`）

`deps/manifest.json` 锁定了 **51 个本地 checkout**（其中 **28 个构建必需**）及 **3 个 Turnip Stage 2 pin**。核心必需仓库：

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

## 3. 宿主工具（R55 离线构建必需）

- macOS Intel (`x86_64`) + Xcode Command Line Tools（`xcrun` / Apple Clang）
- Python `>= 3.11`（**严禁使用 `python -O`**，构建脚本依赖 `assert`）
- `git`、`adb`（仅真机调试/拉图需要，位于 `~/Library/Android/sdk/platform-tools/adb`）
- 环境变量通过 `source env.sh` 加载（均使用相对路径与 `$HOME`，无硬编码用户名）。

## 4. Turnip Stage 2 缺口（构建 Metal 用户态 bundle 时需要）

以下组件在当前 Intel Mac 上尚未安装（不影响 R55 Stage 1 内核构建）：

- **上游源码**：
  - Mesa `85fda3b36405bcaea8bffc64aa4f2651dc90770d`（需应用 `port-full74/UniXNU/patches/mesa/` 下 36 个补丁）
  - `metal2vulkan` `87a869f7fc4b73265d4812c40d8cccb6a83c7b17`
  - （`AdrenoMetal-bfb49d4` 已在本地）
- **SDK**：`iPhoneOS.sdk`（目前仅安装了 `MacOSX.sdk`）
- **构建工具**：`meson`、`ninja`、`glslangValidator`、`ld64.lld`、`bison >= 3.7`（系统自带为 GNU Bison 2.3）
- **Rust 工具链**：`1.98.0` + `rust-src` + `arm64e-apple-ios` target（本机 `~/.cargo/bin` 目前为 `1.99.1` 且未在默认 `PATH`）
