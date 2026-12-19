# Ace6T-iOS18 — OnePlus Ace 6T (PLR110) Native iOS 18.6.2 RAM-Boot

在 **OnePlus Ace 6T (`PLR110` / `OP6117L1` / 16 GB / `SM8845` / Adreno 829 `0x44030a20`)** 上基于 **UniXNU** 进行 **iPhone15,3 D74AP iOS 18.6.2 (`22G100`)** 纯 RAM 引导移植研究仓库。

> **安全边界（必读）**：严禁在未显式授权目标 BOOT ID 的情况下操作真机、刷写分区、切换槽位或擦除 `efisp`。严禁修改原机 `efisp.img` 备份。严禁在仓库中提交 IPSW、厂商固件、备份、日志、照片、密钥或账号信息。详见 [reports/SAFETY.md](reports/SAFETY.md)。

## 当前状态（截至 2026-12-19）

| 里程碑 | BOOT ID | 镜像 / 内核 SHA-256 | 状态 |
|---|---|---|---|
| **R54**（最近实机） | `501913530350224b` | `10195e91...926f70f` / `0a358de9...c8c80` | **已实机验证**：8 核、50 FPS WC 写屏、3118/3118 零拒帧、电源键息/亮屏与音量键正常、APFS 关机卸载归零（`CPU halted`）；遗留 `Halt/Restart Timed Out`、首次 Hello 触控死锁、向导转圈 |
| **R55**（当前暂存） | `ff75e2b91b4fc9db` | `76700b57...121850` / `72b51e35...9aa2a8` | **离线构建已通过，待实机验证**（tag `r55`）：PSCI `SYSTEM_OFF` 关机、跳过向导 `plr-skip-setup=1`、首次触控 `IOProviderMergeProperties` 竞态修复、Turnip Stage 1 内核合入（`PLR_A829_UC=1` 开关） |

完整研发轮次与遗留问题见 [docs/DEVLOG.md](docs/DEVLOG.md)，GPU / Metal 路线见 [docs/TURNIP.md](docs/TURNIP.md)，历史技术债见 [TECH-DEBT.md](TECH-DEBT.md)，目标与边界见 [GOAL.md](GOAL.md)。

## 新克隆 / Fork 快速上手

仓库采用默认拒绝 `.gitignore`，**不包含** 上游大仓库、Apple IPSW、Qualcomm 固件、构建产物、日志与照片。

1. **检查宿主工具与本地专有输入**（只读，不碰手机）：
   ```bash
   python3 -B tools/check-inputs.py
   ```
2. **查看并拉取固定 commit 的上游开源依赖**（详见 [docs/DEPENDENCIES.md](docs/DEPENDENCIES.md)）：
   ```bash
   python3 -B tools/bootstrap-deps.py --dry-run
   python3 -B tools/bootstrap-deps.py --apply
   ```
3. **补齐不可入库的专有/本机输入**（`packages/d74ap/`、`device/gpu/`、`device/live.dts`、NDK、Mu UEFI、mtools、`work/venv`），再次运行 `python3 -B tools/check-inputs.py` 直至 `missing=0 mismatch=0`。
4. **离线构建与打包（R55 实测通过流水线，务必保留 `PLR_STAGE_ONLY=1`）**：
   ```bash
   source env.sh
   PLR_STAGE_ONLY=1 PLR_PROJECT_ROOT="$PWD" bash work/full74/kernel.sh
   PLR_STAGE_ONLY=1 PLR_TOUCH_IMAGE=1 PLR_PROJECT_ROOT="$PWD" python3 -B work/full74/payload.py
   PLR_STAGE_ONLY=1 PLR_PROJECT_ROOT="$PWD" python3 -B work/full74/mu.py
   PLR_STAGE_ONLY=1 PLR_PROJECT_ROOT="$PWD" bash work/full74/compile.sh
   PLR_STAGE_ONLY=1 PLR_TOUCH_IMAGE=1 PLR_PROJECT_ROOT="$PWD" python3 -B work/full74/pack.py
   ```
   > 仅在离线验证完构建且获得明确实机授权后才进行真机引导；不要省略 `PLR_STAGE_ONLY=1`。
   > 如需启用 Turnip Stage 1 用户态接口（需先完成 Stage 2 用户态 bundle），在 `payload.py` 额外传入 `PLR_A829_UC=1`。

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
