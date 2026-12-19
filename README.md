# Ace6T-iOS18 — OnePlus Ace 6T (PLR110) Native iOS 18.6.2 RAM-Boot

在 **OnePlus Ace 6T (`PLR110` / `OP6117L1` / 16 GB / `SM8845` / Adreno 829 `0x44030a20`)** 上基于 **UniXNU** 进行 **iPhone15,3 D74AP iOS 18.6.2 (`22G100`)** 纯 RAM 引导移植研究仓库。

> **安全边界（必读）**：严禁在未显式授权目标 BOOT ID 的情况下操作真机、刷写分区、切换槽位或擦除 `efisp`。严禁修改原机 `efisp.img` 备份。严禁在仓库中提交 IPSW、厂商固件、备份、日志、照片、密钥或账号信息。详见 [reports/SAFETY.md](reports/SAFETY.md)。

## 当前状态（2026-12-19）

[系统卷导出、核验及分段恢复](docs/D74AP-VOLUMES.md) · [R57 审计报告](docs/R57-RESULTS.md) · [检查快照](docs/R57-checks.json) · [研发记录](docs/DEVLOG.md)

| 轮次 | BOOT ID | 状态 |
| --- | --- | --- |
| R57 | `6e1ef5e93d214c36` | 完成离线构建和镜像核验，尚无实机日志。GPU、Wi-Fi、音频输出、图标、电池图表和传感器待验证 |
| R56+ | `f32ca18d2e079845` | 最近实机归档。12 次 backboardd SIGBUS，间隔中位 53.807 秒。只有首次保留可定位 PC |
| R55 | `ff75e2b91b4fc9db` | 归档证实 OS、SystemOS、Data 挂载。其 38 个传输文件与 R56+、R57 同批 |

R57 仍缺 [基带和通话链路](docs/R57-CELLULAR.md)、[麦克风采集](docs/R57-MIC.md) 和 [物理相机流](docs/R57-CAMERA.md)。灯光默认禁写。另见 [指南针](docs/R57-MOTION.md)、[电源与设置图标](docs/R57-POWER.md)、[Turnip](docs/TURNIP.md)。

## 从干净克隆审阅

仅审查源码时不需要镜像、手机或 Xcode。下列检查依赖 Python 3.11+，只验证源码、记录一致性和日志回放。

```sh
python3 -B tools/tests/r57/test-source.py
python3 -B tools/tests/r57/test-watch.py
```

## R57 构建环境

仓库不含 Apple IPSW、厂商固件、系统卷、密钥和设备日志。请先读 [依赖说明](docs/DEPENDENCIES.md)。在准备完整的 macOS 工作区中，先核对上游提交及本机输入。bootstrap 的默认模式只列出计划。

```sh
python3 -B tools/bootstrap-deps.py --turnip-stage2 --dry-run
python3 -B tools/gen-manifest.py --check
python3 -B tools/check-inputs.py
```

下面是 R57 离线流水线，要求已准备完整的板级输入、补丁和同批媒体。仅需拿到可读 APFS 的工作区使用上面的卷指南即可。

```sh
set -e
source env.sh
export PLR_STAGE_ONLY=1 PLR_TOUCH_IMAGE=1 PLR_PROJECT_ROOT="$PWD"
py=work/venv/bin/python
scripts=port-full74/device/scripts
"$py" -B "$scripts/build-plr-turnip.py"
"$py" -B "$scripts/build-plr-userspace.py"
"$py" -B "$scripts/build-plr-camera.py"
bash work/full74/kernel.sh
"$py" -B work/full74/payload.py
"$py" -B work/full74/darwin.py
"$py" -B work/full74/mu.py
bash work/full74/compile.sh
PLR_TOUCH_IMAGE=1 PLR_STAGE_ONLY=1 "$py" -B work/full74/pack.py
"$py" -B tools/tests/r57/test-image.py
```

## 目录结构

| 路径 | 作用 |
|---|---|
| `port-full74/` | 主内核/板级移植（`board.toml`、`soc/`、`device/package/`、`device/patches/xnu/`、`device/scripts/`） |
| `work/full74/` | Mu UEFI 封装、FAT32 payload、USB 收卷与 CDC 采集、R31–R50 复盘文档 |
| `scripts/` / `src/` | 构建必需的公共辅助脚本（`macho_methods.py`）与 RAM root/卷管理源码 |
| `deps/manifest.json` | 固定版本的上游 Git 依赖清单与 Turnip Stage 2 pin |
| `tools/` | `gen-manifest.py`、`bootstrap-deps.py`、`check-inputs.py` |
| `docs/` | `DEVLOG.md`（研发日志）、`DEPENDENCIES.md`（依赖补齐）、`TURNIP.md`（GPU 路线）、`archive/gpt-handoff-r50/`（历史交接归档） |
| `reports/` | 内存预算、C.11 兼容性、离线重建与安全红线报告 |
| `env.sh` | 宿主工具链路径环境变量模板 |

## 许可证

本仓库原创代码与补丁采用 [BSD-2-Clause-Patent](LICENSE)；少数 MIT 文件及第三方归属见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。Apple 与 Qualcomm/OnePlus 专有内容均**不在**本仓库分发。
