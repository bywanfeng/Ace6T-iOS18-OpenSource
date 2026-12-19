# PLR110 · UniXNU iOS 18.6.2 技术债排查与还债清单

> 编制时间：2026-12-19（接手 R50 基线后，基于源码、`xnu.log` 与构建脚本实地考古，非二手转述）  
> 基线指针：`pending = dfa2b4aabce4be5a`（R49，最近实发）｜`touch-staged = 82f5e9074fafcfe9`（R50，未实发，SHA-256 `30cacfed60a41343b47f3c1f9f10f7b1a7ca588bb0119e3cf349fa378f9dc4e6`）｜`staged = cdea4183fd0e9e6f`（过期 R42 默认版）  
> 原则：**先保持 R50 原样作为可复核对照，不破坏其镜像与回读基线；R50 实机结果回来后（或另开实验分支），按本文 P0 → P3 顺序一条一条还债。**

---

## 一、已完成的前置清理（2026-12-19）

- 释放磁盘约 **86 GiB**（已用 `308 GiB` → `223 GiB`，可用 `151 GiB` → `237 GiB`，占用率 `68%` → `49%`）：
  - 删除废弃 D64AP（iPhone14,3）供体与衍生目录：`packages/iPhone14,3_18.6.2_22G100_Restore.ipsw`、`packages/ipsw/`、`packages/ramroot/`、`work/fw-next/`、`work/data-seed/`
  - 删除零引用旧分支与实验目录：`port`、`port-high74`、`port-entry`、`port-mmu`、`port-boot74`、`work/board/builds`、`work/xnu-build/build`、`work/arm-abi`、`work/kernel-port`、`work/mu-pool74`、`work/mu-pool`、`work/mu-boot74`、`work/mu-usb`、`work/mu-ram`、`work/mu-xnu`、`work/uefi-observe`、`work/uefi-chain`、`work/unixnu-entry`
  - 解开 `work/mu-high74/{inputs,inputs.json,extras.json,upstream}` 四层套娃软链接（`mu-high74 → mu-mmu → mu-xnu → mu-high`），逐文件 SHA-256 核验后实体化，随后瘦身 `work/mu-high`、`work/mu-mmu`、`work/mu-pass`
  - 校验 `Gemini-Handoff-R50/Delivery/04-Archive-images.tar.zst` SHA-256 一致后，删除 `work/full74/out/` 中 8 个无引用的未发废构建目录及 56 个旧轮次目录的 `boot.img`（保留全部历史日志、`submitted.json`、`boot.json`、`source/` 及 R46–R50 / `staged` 完整目录）
- 验证结果：R46–R50 镜像、`media.json`、`serve.plan()`（38 段）、23 个跨目录活锚点、50 个活跃 Python 脚本 `py_compile` 全部通过。

---

## 二、真机运行与核心功能技术债（P0）

### P0-1　写屏链路：从 nGnRnE 慢写到 WC 后的次级瓶颈
- **现状与证据**：
  - R49 `xnu.log` L677/L686：`PLR A829 frame=1 ... submit_us=2701 verify_us=1655 store_us=516611`、`PLR copy F1 src=300 dst=100 prep_us=11470 copy_us=520995 total_us=532862 a829=1`。
  - **`dst=100` = `kIOMapInhibitCache`（Device-nGnRnE 强序非缓存）**。`copyScaled()` 对 `1272×2800×4 = 14,246,400 B` 做 `1,780,800` 次 `volatile uint64_t` `str`，每次等总线 ACK（`~290 ns/次`，吞吐仅 `~26 MB/s`），占总耗时 **96.95%**。
  - R50 通过 [plr-display-50.patch](port-full74/device/patches/xnu/plr-display-50.patch#L20-L32) 将 `0xfc800000` 切到 `VM_WIMG_WCOMB`（`dst=400`），但**硬编码**了物理地址 `0xfc800000`、宽高 `1272×(2656|2800)`、行距 `5088`。
- **WC 生效后立刻暴露的次级债**：
  1. [PlrDisplay.cpp](port-full74/device/package/PlrDisplay.cpp#L83-L84) 每帧对整块 ~15 MiB 源 IOSurface 调用 `flush_dcache64`（`prep_us ≈ 8.5–11.5 ms`）。
  2. [PlrA829.cpp](port-full74/device/package/PlrA829.cpp#L127) 在 `input == Input::ImageBuffer` 时**每帧**执行 `checkScaled()`（`verify_us ≈ 1.66 ms`），并多次 `dsb sy`。
  3. [PlrDisplay.hpp](port-full74/device/package/PlrDisplay.hpp#L75-L97) `copyScaled()` 使用普通 `volatile uint64_t` 标量写，未使用 NEON/`stnp` 流式写入。
  4. [PlrDisplay.cpp](port-full74/device/package/PlrDisplay.cpp#L72-L78) 每帧按页遍历 `canvas->getPhysicalSegment` 做防重叠检查。
- **还债方案**：
  1. 先用 R50 实机确认 `dst=400` 与新 `store_us`。
  2. 将帧缓冲属性从“硬编码 `0xfc800000`”改为校验 boot_args/GOP 实际描述。
  3. 仅在必要时做 cache invalidate（或区分 dirty/CPU-written surface），`checkScaled()` 仅首帧/分辨率切换抽检，评估 `copyScaled()` 改为 16B/64B 非临时写或直出 DPU（见长期路线）。
- **验收**：同场景 `F1/F16` 拆解 `prep_us`、`submit_us`、`verify_us`、`store_us` 与实际完成帧率。

### P0-2　显示被拒（`reason=2`）与关屏停更（`blank swap` 被整段删掉）
- **现状与证据**：
  - [PlrGop22G100.patch](port-full74/device/package/PlrGop22G100.patch#L122-L148) 与 [L337-L346](port-full74/device/package/PlrGop22G100.patch#L337-L346) 删除了上游 `GopFramebuffer` 原有的 `if (!surface)` **blank swap（空帧/置黑）** 分支。
  - [PlrGop22G100.patch](port-full74/device/package/PlrGop22G100.patch#L328-L332) 仅放行 **单图层**（`!surfaces[1] && !surfaces[2] && !surfaces[3]`）、**精确 `1290×2796`**、`BGRA`、`planes==0`；空帧、多图层、YUV/NV12 都会在 [NativeLegacyDisplay.cpp](port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree/package/NativeLegacyDisplay.cpp#L1750-L1753) 被拒为 **`reason=2`**。
  - **R46 vs R49 对比**：
    - R46（`xnu.log` L1589–1611）：`verify_swap failed` 137/138 → `powerstate 0` → SpringBoard 崩后重启拉回 `powerstate 1`。
    - R49（`xnu.log` L1252–1255）：`verify_swap failed` 56/57 → `powerstate 0`，但 PID 317 未再崩、且无 `plr-keep-awake=1` 与唤醒键驱动，于是屏幕死停在 `powerstate 0`（后台 8/8 watchdogd 仍活了 68 轮）。
  - R50 **只补了 `PLR swap` 日志**，尚未恢复 blank swap。
- **还债方案**：根据 R50 `PLR swap slots=... masks=... dims=... opts=... blank=...` 实测结果，若确认 `blank=1`，按上游逻辑恢复安全的纯黑填充与队列退队；同时逐步评估多图层/尺寸兼容策略。
- **验收**：关屏/过渡动画不再触发拒帧卡死，且可区分“真置黑”与“非法请求”。

### P0-3　SpringBoard 必现崩溃（`LockedContentServices` `addObject:nil`）
- **现状与证据**：
  - R46（PID 26）与 R49（PID 27）还原 slide 后调用点完全一致：`0x25310ba18`（[metadata-46.txt](work/full74/evidence/merge-47/metadata-46.txt#L111-L118)）。
  - `LockedContentServices` `_processMetadataChangeForBundleIdentifiers:` 遍历 `knownExtensions`：先 `[set addObject:[ext bundleIdentifier]]`，再 `[set addObject:[ext containerBundleIdentifier]]` —— 后者为 `nil` 触发 `NSInvalidArgumentException`。
  - R46 连续崩了 5 次，R49 崩了 1 次后继任 PID 317 存活。
- **还债方案**：离线核查 D74AP 22G100 中 `knownExtensions` 来源及 LaunchServices 注册，定位缺 `containerBundleIdentifier` 的扩展包及其宿主/容器信息；**严禁**全局吞异常或填假值。
- **验收**：首个 SpringBoard PID 稳定存活，不再在 `0x25310ba18` 抛出 `addObject:nil`。

### P0-4　两颗 P 核（`cpu=6, 7`）长期 `timer=0 ipi=20` **[R51 已修，待实机验证]**
- **根因已确认（非 GIC/硬件/唤醒故障）**：
  - SM8845 启用 `__ARM_AMP__=1` 后静态选中 Edge 调度器（`CONFIG_SCHED_EDGE=1`），但无 CLPC/perfcontrol 驱动调用 `sched_perfcontrol_edge_matrix_set()`。
  - `osfmk/kern/sched_clutch.c:1382` 默认所有线程组偏好 `pset0`（E 核簇 `cpu=0..5`）。
  - `osfmk/kern/sched_clutch.c:5231-5236` (`sched_edge_cpu_init_completed`) 将 `E -> P` 边写死为 `{.sce_migration_weight = 0, .sce_migration_allowed = 0, .sce_steal_allowed = 0}`，导致无任何 unbound 线程能迁移或被偷取到 `cpu=6, 7`。
  - `ipi=20` 仅来自广播/TLB shootdown IPI，证明 GIC/redistributor/PPI/MPIDR 全正常。
- **R51 已落地修复**：
  1. 新增 [plr-edge-ep.patch](port-full74/device/patches/xnu/plr-edge-ep.patch)（`series` 第 69 项）：在 `#if defined(BCM2837)` 下打开 `E -> P` 边 `{.sce_migration_weight = 64, .sce_migration_allowed = 1, .sce_steal_allowed = 1}`。
  2. [PlrVolumeProvider.cpp](port-full74/device/package/PlrVolumeProvider.cpp) 在 `T180/T220/T300` 调用 `plr_smp_report()`。
- **待查**：`ArmCpu.cpp:1349` `armcpu_spi_attach()` 仍将外部 SPI 中断绑死 CPU 0；`HAS_CLUSTER` 未定义（切勿盲开）。
- **验收**：R51 实机 `F1` 及 `T180/T220/T300` 中 `cpu=6, 7` 出现非零 `timer` 与持续增长的 `ipi`。

### P0-5　触控与电量计细节债
- **触控**：R49 `PLR touch lift=16 hid=313 reject=0 invalid=0 client=1 enqueue=313 drop=-1 head=9840 tail=9840` 证明 S3910 → HID → UserClient 早已打通且对端在消费；`drop=-1` 只是 `DebugState` 缺键，**不要再误判成触控链路没通**。R46 未推进主因是缺 `home-button-type=2`（R47/R49 已补），R49 主因是 1.75 FPS + 息屏。
- **电量计**：[PlrGaugeBus.hpp](port-full74/device/package/PlrGaugeBus.hpp#L18-L162) 与 [PlrBattery.cpp](port-full74/device/package/PlrBattery.cpp#L53-L115) 在 `IOWorkLoop` 上用 CPU bit-bang 开漏 I2C，每 5 秒 map/unmap 两次 GPIO 68/69，SCL 延展死等最长 3 ms，且无外部供电/充电状态（需 PMIC GLINK）。后续应改为常驻映射或独立线程，并把超时退避做干净。

---

## 三、脆皮构建系统与跨目录耦合债（P1）

### P1-1　`str.replace()` + `assert` 动态缝合怪
以下构建脚本在编译期现场 `git archive` / 复制上游源码，再用大量精确字符串 `replace()`、硬编码 SHA-256、正则扫汇编和写死 D74AP 22G100 虚拟地址缝合：
- [port-full74/build.py](port-full74/build.py#L31-L101)：直接向 `port-full74/XnuPrelink/` 与 `port-full74/plr-cpu/` 解压打补丁并做 `src.count(...) == 1` 替换；
- [plr_a829.py](port-full74/device/scripts/plr_a829.py)：写死 GMU 固件 SHA、section 剪切字符串替换、`.section __DATA_CONST,__const` → `__DATA,__data`；
- [plr_accel.py](port-full74/device/scripts/plr_accel.py)、[plr_aes.py](port-full74/device/scripts/plr_aes.py)、[plr_legacy.py](port-full74/device/scripts/plr_legacy.py)、[plr_usblog.py](port-full74/device/scripts/plr_usblog.py)、[build-plr-power.py](port-full74/device/scripts/build-plr-power.py)、[build-plr-touch.py](port-full74/device/scripts/build-plr-touch.py)：写死 KC 摘要、vtable 地址（如 `0xfffffff007d8f880`、`0xfffffff007d756b8`）与汇编指令校验。
- **风险**：优点是防 ABI 悄悄漂移；缺点是**无法正常做源码级修改/升级/diff 审查**，报错信息晦涩。
- **还债方案**：
  - 将稳定下来的源码改造转为标准 `.patch` 文件（而非 Python `section()` / `str.replace()`）；
  - 将“ABI 核验（vtable/地址/摘要）”与“源码构建”解耦，单独抽成 `verify-abi.py`；
  - 将动态生成目录隔离到 `port-full74/out/generated/`，不要混写进源码目录。

### P1-2　`work/full74/payload.py` 参数白名单死断言
- **位置**：[work/full74/payload.py](work/full74/payload.py#L29-L33)
- **问题**：`assert args == base_args + [v for v in optional if v in args]` 把 `kernel_args` 的**每个参数名和顺序**写死锁死。改任何参数测试（如关掉 `plr-a829=1` 或加新调试参数）都会直接崩在构建期。
- **还债方案**：改为只校验真正有安全/依赖约束的不变量（如 `plr-keep-awake=1` 依赖 `plr-same-build=1`、`wdt_logging=2` 与 `plr-spi4=1` 互斥/条件规则），放开普通实验参数。

### P1-3　仍然存活的 11+1 个跨目录硬耦合
`work/mu-high74` 的 4 层软链接套娃虽已拆除，但 `work/full74/` 活跃构建仍散落硬引用着大量早期目录：

| 被引用历史目录 | 大小/性质 | 调用方 |
|---|---|---|
| `port-d74/out/.../fileset-reference` | **1.3 GB**（仅取 1 组参考文件） | `port-full74/device/scripts/plr-reference.sh` |
| `work/mu-order/uefi/mu` | 241 MB（活模板依赖） | `mu.py`、`env74.py`、`trace_plr.py` |
| `work/mu-high74/{uefi/mu,inputs}` | ~539 MB（已解套） | `mu.py`、`env74.py`、`pack.py`、`dxe-replay.py` |
| `work/mu-pass/out/56af9709.../roundtrip-*.json` | 2.3 KB（锚点） | `pack.py`、`selected.py` |
| `work/mu-mmu/out/ad0c7ff4.../roundtrip-*.json` | 3.2 KB（锚点） | `selected.py` |
| `work/mu-high/owner/zero_header.py` | 1 KB | `work/mu-order/package.py` |
| `work/mu-board/cable` | 296 MB | `serve.py` |
| `work/mu-panel/provider` | 47 MB | `c11.py`、`ep0_replay.py`、`PlrUsbSoc.h` |
| `work/mu-tools/edk2/BaseTools` | 68 MB | `compile.sh` |
| `work/mu-exec` | 351 MB | `dxe-replay.py` |
| `work/fw-d74` / `work/fw-link74` / `work/plr-cable` | 8.1 GB | `darwin.py`、`cable.py`、`serve.py` |

- **还债方案**（一步步收拢，别一次性大搬家）：
  1. **最划算第一刀**：把 `port-d74` 里的 `fileset-reference`（及 `-lto`）单独拷到 `work/island/fileset-reference/`，更新 `plr-reference.sh` 后即可删掉整个 `port-d74/`（再省 **~1.2 GB**）。
  2. 把 `mu-pass`/`mu-mmu` 那两个 2–3 KB 的 roundtrip JSON 锚点收进 `work/full74/conf/anchors/`，彻底告别 `work/mu-pass`、`work/mu-mmu`。
  3. 后续新建 `deps/` 或 `tools/` 收拢 `serve.py`、`BaseTools`、`mu-panel/provider`、`plr-cable` 等活依赖，消除“用 10 个历史实验目录拼装当前构建”的状态。

### P1-4　环境路径硬编码
- [port-full74/build.py](port-full74/build.py#L16)、[work/full74/compile.sh](work/full74/compile.sh#L11)、[work/full74/photo.py](work/full74/photo.py#L12) 硬编码了 `$HOME/Library/Android/sdk/ndk/28.2.13676358/...`、`cmake/3.31.6`、`platform-tools/adb`；`independent.py` 硬编码 launchd `PATH`。
- **还债方案**：统一抽到一份 `env.sh`（支持环境变量覆盖），不要散写在各脚本里。

### P1-5　无统一 Git 版本控制
- 工程根目录不是 Git 仓库，`port-full74/device/` 和 `work/full74/` 靠“每轮往 `out/<ID>/source/` 塞一份拷贝”做版本快照。
- **还债方案**：在 `port-full74/device/` 与 `work/full74/`（排除 `out/`、`logs/`、`uefi/`、`*.img`）下建干净的本地 Git 仓库管理核心源码与脚本，从此改代码能 `git diff` / `git revert`，不再靠人工写 `CHANGES.md`。

---

## 四、XNU 补丁“叠叠乐”与代码卫生债（P2）

### P2-1　同一文件反复叠加 4–12 层补丁
在 [port-full74/device/patches/xnu/series](port-full74/device/patches/xnu/series) 的 **68 个补丁**中，热点文件被反复叠打：

| 被改次数 | XNU 源文件 | 叠加补丁列表 |
|---:|---|---|
| **12x** | `osfmk/console/video_console.c` | `plr-console-2x`, `plr-live-log`, `plr-stall-progress`, `plr-ram-start`, `plr-frame-progress`, `plr-first-frame-window`, `plr-idle-timer`, `plr-launch-window`, `plr-first-service-timeout`, `plr-hello-session`, `plr-smp-topology`, `plr-display-50` |
| **9x** | `bsd/kern/kern_exec.c` | `public-entitlements-header`, `plr-mount-group`, `plr-verified-root`, `plr-systemos-cache`, `plr-exec-wire-log`, `plr-ram-start`, `plr-same-build`, `plr-first-service-timeout`, `plr-display-50` |
| **7x** | `osfmk/kern/exception.c` | `plr-init-fault`, `plr-service-exit`, `plr-live-log`, `plr-stall-progress`, `plr-first-service-timeout`, `plr-springboard-abort`, `plr-hello-session` |
| **6x** | `BCM2837.h` / `start.s` / `machine_routines.c` | 早期移植 + 多轮诊断补丁混杂 |
| **5x** | `osfmk/arm64/arm_vm_init.c` | 4K 分页 + fileset 记账 |
| **4x** | `bsd_init.c` / `kern_exit.c` | 挂载、重启、退出日志混杂 |

- **核心问题**：**功能补丁**（如 `plr-union-app-scan`、`plr-mount-group`、`plr-systemos-cache`、`plr-display-50`）与**一次性调试埋点**（如 `plr-stall-progress`、`plr-frame-progress`、`plr-first-frame-window`、`plr-launch-window`）严重混揉，改一行 `video_console.c` 就可能引发连锁上下文冲突。
- **还债方案**（按主题合并，但**保留功能边界**）：
  - 先区分“必须常驻的功能补丁” vs “仅诊断用的采样补丁”；
  - 对稳定的功能模块（如 `plr-same-build` + `plr-keep-awake`、控制台 WC/2x、异常处理与 abort 记录）按模块收口，逐步将 68 个碎片补丁压缩到清晰可维护的 ~20 个主题补丁。

### P2-2　构建隐蔽陷阱与过期目录（已排雷）
- **陷阱记录（2026-12-19 实测踩坑）**：
  - `port-full74/device/scripts/build-xnu-4k-baseline.sh` 会被 UniXNU **隐式同名覆盖**上游脚本（并非死脚本，已从 Git `014ad72` 恢复）；删 `device/scripts/` 文件前必须先核对上游同名脚本。
  - 在工程根启用 Git 后，`git apply` 在子目录会向上查找父 `.git`（已给 `build.py`、`plr_a829.py` 加 `GIT_CEILING_DIRECTORIES`）。
  - `work/full74/link/build.sh` 原先隐式蹭用 `/Applications/ChatGPT.app/.../rg`（已在 `darwin.py` 改为标准 `grep -E`）。
- **仍待清理**：
  - `work/full74/out/staged` 仍指向过期的 R42 未发版 `cdea4183fd0e9e6f`（182 MB）
  - `work/full74/` 顶层 33 个脚本中混杂了早期一次性回放/诊断工具和正式主线工具，后续可分目录归置。

### P2-3　重复与过期的文档
- 根目录 [README.md](README.md) 仍停留在 D64AP + 旧 `port/` 阶段，直接误导新手。
- `Gemini-Handoff-R50/` 内 `guide/` 与 `Delivery/01-Gemini/` 完全重复；`Gemini-Handoff-R50` 总占 **9.4 GiB**（其中 `03-D74AP-media.tar` 占 8.1 GiB，与 `packages/d74ap` 重复；但 `04-Archive-images.tar.zst` 506 MB 是全部历史 `boot.img` 的唯一冷备，**务必保留**）。
- `work/full74/README.md` 与 `GOAL.md` 把从 R1 到 R50 的所有历史流水账堆在顶部/同一页，建议拆为“当前状态一页纸”+ `docs/history/`。

---

- **R51 已顺手还掉的过度防御项**：
  - `work/full74/payload.py`：解除 `kernel_args` 顺序/白名单死断言，保留非空/无重复/依赖校验；
  - `work/full74/pack.py`：NDK 路径接入 `PLR_CLANG_BIN`；
  - `port-full74/device/package/PlrA829.cpp`：`checkScaled()` 从每帧校验改为每种 `input` 模式首帧校验一次（省 ~1.66 ms/帧，避免动态内容误杀 GPU 缩放）；
  - `port-full74/device/package/PlrBattery.cpp`：连续失败时增加 5s→10s→20s→60s 指数退避，防止总线无应答阻塞 `IOWorkLoop`。
- **当前最新离线候选 R51**：`e084826a62981de1`（SHA-256 `eb5cdb7365ed46076a123d4949a6b7917006c4254d38b80d5dc4e1c6c56f0196`，`touch-staged`，未实发）；原 R50 `82f5e9074fafcfe9` 完整保留。

## 五、推荐的还债执行顺序

1. **不动 R50 镜像本身**——先保留 `82f5e9074fafcfe9` 随时可做实机对照。
2. **第一批零风险结构还债（已于 2026-12-19 完成）**：
   - [x] 建立 `port-full74/device` + `work/full74` 核心代码的本地 Git 仓库（P1-5）；
   - [x] 重写精简根 [README.md](README.md) 为准确入口（P2-3）；
   - [x] 搬出 `port-d74` 里的 `fileset-reference` 至 `work/island/fileset-reference/` 并清掉 `port-d74/`，收拢 2 个 roundtrip JSON 锚点至 `work/full74/conf/anchors/` 并清掉 `work/mu-pass/`、`work/mu-mmu/`（P1-3 第一、二刀）；
   - [x] 清理确认零引用的 `build-xnu-4k-baseline.sh`、`plr-kpi-reference.py`（P2-2）；
   - [x] 抽离统一 [env.sh](env.sh) 并在 `compile.sh`、`build.py`、`photo.py`、`selected.py` 接入（P1-4）。
3. **R50 实机回来后，针对真实数据开刀（P0）**：
   - 若 `PLR swap` 确认是 `blank=1` → 恢复 blank swap（P0-2）；
   - 根据 `dst=400` 耗时 → 砍掉多余 `flush_dcache64` / 每帧 `checkScaled()` / 升级 `copyScaled()`（P0-1）；
   - 补 `T180/T220/T300` 的 `PLR SMP` 输出，查清 P 核 `cpu=6,7` `timer=0`（P0-4）；
   - 追查 `LockedContentServices` 缺失 `containerBundleIdentifier` 的具体扩展（P0-3）；
   - 顺手松绑 `payload.py` 死断言（P1-2）。
4. **中期治本（P1-1 / P2-1）**：
   - 将 Python `str.replace()` 缝合脚本逐步转为标准 patch + 独立 `verify-abi.py`；
   - 按模块合并 68 个 XNU 叠叠乐补丁。
