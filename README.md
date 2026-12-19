# 一加 Ace 6T（PLR110 16 GB）· UniXNU iOS 18.6.2 原生 RAM 启动

目标：在国行 **PLR110 / OP6117L1 / 16 GB** 上通过临时 RAM 引导运行 **iPhone15,3 D74AP iOS 18.6.2（22G100）**，进入可交互的 SpringBoard，保持 ColorOS A 槽与个人数据完好。**禁止刷写分区、切槽、擦除 `efisp`，禁止在此无 SEP 环境登录真实账号。**

## 当前状态入口（不要看旧归档）
- 当前目标与里程碑：[GOAL.md](GOAL.md)
- 技术债清单与还债路线：[TECH-DEBT.md](TECH-DEBT.md)
- 最近实发 **R49**（`dfa2b4aabce4be5a`）：[work/full74/REVIEW-49.md](work/full74/REVIEW-49.md)（8 核与 A829 缩放已跑通，因 `dst=100` nGnRnE 写屏慢，F55 后 `powerstate 0` 停更）
- 当前待测 **R50**（`82f5e9074fafcfe9`，**未实发**）：[work/full74/READ-50.md](work/full74/READ-50.md)（合入 `plr-fb-wc=1` 写合并、NFG8011B 电量计、`plr-keep-awake=1` 亮屏偏好、拒帧诊断）
- 历史完整交接手册：[Gemini-Handoff-R50/Delivery/Gemini-接手手册.md](Gemini-Handoff-R50/Delivery/Gemini-接手手册.md)

## 核心目录结构
| 路径 | 作用 |
|---|---|
| `port-full74/` | 主内核与板级移植入口（`build.py`、`device/board.toml`、`device/package/`、`device/patches/xnu/`） |
| `work/full74/` | 正式固件生成、FAT 打包、USB 收卷、CDC 日志采集与实机复盘 |
| `work/island/fileset-reference/` | 固定 XNU fileset 参考二进制与 KPI 基线（从旧 `port-d74` 收拢） |
| `work/full74/conf/anchors/` | 历史设备锚点 roundtrip JSON（从旧 `mu-pass`/`mu-mmu` 收拢） |
| `packages/d74ap/` | D74AP 22G100 供体与三卷介质输入 |
| `packages/ColorOS-C11-stock/` | 原厂 C.11 分区镜像参考 |
| `backups/` | 原机 `efisp.img` 双副本备份（**只读保留，严禁修改**） |
| `env.sh` | 统一宿主工具链环境变量配置（NDK / CMake / platform-tools / `ADB_LIBUSB=1`） |

## 快速只读检查（不碰手机）
```bash
# 查看当前选择指针
for name in pending touch-staged staged; do
  printf '%s  ' "$name"
  cat "work/full74/out/$name"
done

# 回放 R49 原始串口摘要
work/venv/bin/python -B work/full74/bootresult.py work/full74/out/dfa2b4aabce4be5a

# 校验 38 段 D74AP 介质表与文件
work/venv/bin/python -B -c "import sys; sys.path.insert(0, 'work/full74'); import serve; print(len(serve.plan()))"
```

## 常用构建流水线（仅在离线修改后按需执行）
> 不要直接不带 `PLR_STAGE_ONLY=1` 运行默认打包入口，以免覆盖 `pending`。

1. `bash work/full74/kernel.sh` — 运行 `port-full74/{build,verify,verify-collection,check-layout,loader}.py`
2. `bash work/full74/loader.sh` — 增量编译并链接 `DarwinBoot.fw.efi`
3. `work/venv/bin/python -B work/full74/payload.py` — 生成 128 MiB 内存 FAT（`PLR_TOUCH_IMAGE=1` 启用触控参数）
4. `bash work/full74/build-fw.sh` — 构建 Mu DXE 并打包 Android v4 临时启动镜像

## 实时日志查看
- 双击 `work/full74/Ace6T 日志.command`，或运行 `work/venv/bin/python -B work/full74/bootlog.py --once`。

## 实机操作红线
- 仅在机主明确授权指定 BOOT ID 时执行单次临时引导（`ADB_LIBUSB=1` + 独立 `serve.py` 收卷进程，禁止自动重试）。
- 详细流程与历史说明见 [work/full74/README.md](work/full74/README.md) 及 [reports/SAFETY.md](reports/SAFETY.md)。
