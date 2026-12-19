# 研发日志（DEVLOG）

本文按轮次记录 PLR110 引导 **D74AP iOS 18.6.2 (`22G100`)** 的关键改动、BOOT ID、校验哈希与实机结果。严格区分**实机验证**与**离线暂存**。

## R56+ 和 R57

| 轮次 | BOOT ID | 证据 |
| --- | --- | --- |
| R56+ | `f32ca18d2e079845` | 实机归档，12 次 backboardd SIGBUS，间隔中位 53.807 秒，另有一次 SpringBoard SIGABRT |
| R57 | `6e1ef5e93d214c36` | 已离线集成和反向验包，尚无实机结果 |

R56+ 与 R57 的对比和主包摘要见 [审计报告](R57-RESULTS.md) 及 [机器可读快照](R57-checks.json)。两份 D74AP 系统卷及 38 个传输文件的来源见 [卷指南](D74AP-VOLUMES.md)。R57 暴露了蜂窝传输、真实相机帧和录音输入的缺口。

## R51–R55（历史记录）

### R55 — 关机 PSCI OFF、跳过向导、首次触控竞态与 Turnip Stage 1（发布标签时仅暂存，后续有实机记录）
- **Commit / Tag**: `06321f2` / `r55`
- **BOOT ID (`touch-staged`)**: `ff75e2b91b4fc9db`（`pending` 仍指向 R54 `501913530350224b`）
- **`boot.img` SHA-256**: `76700b57724c228e22fb1aef07c9e9810caf3c93b591922d91b0a27065121850`（184,717,312 B）
- **`kernel.macho` SHA-256**: `72b51e35173d6849d37fa0406bbecb5192d324d361680e90116e5d39cd9aa2a8`
- **FAT payload SHA-256**: `1935df55e4b030ede654441c396969ce4a656490bb38fb3d3e9b3fb32c90aa94`（128 MB）
- **主要改动**:
  - `port-full74/device/patches/xnu/plr-restart.patch`：`kPEHaltCPU` 分支调用 PSCI `SYSTEM_OFF` (`0x84000008`)，修复 R54 关机 30s 超时 panic。
  - `port-full74/device/patches/xnu/plr-skip-setup.patch` + `board.toml`（`plr-skip-setup=1`）：仅在已验证 RAM Data 卷以 `O_CREAT|O_EXCL` 写入 `purplebuddy` / `purplebuddy.notbackedup` / `managedconfiguration.notbackedup`（未设 `BKNoWatchdogs`，未伪造激活票据）。
  - `port-full74/device/package/PlrTouchDevice.cpp` & `PlrTouchTransport.cpp`：在 `IOHIDEventDriver` 匹配前注入 `Built-In` / `DisplayIntegrated` / `PrimaryUsagePage=13` / `PrimaryUsage=4`（`IOProviderMergeProperties`），修复 R54 日志 `707-709` 竞态。
  - Turnip Route A Stage 1 合入（`plr-native-sandbox-grant.patch`、`NativeAdrenoABI.h`、`Ace6tA829Runtime.h`、`PlrA829UserClient.cpp`、`plr_a829.py` 12 槽常驻 GMU 上下文、`PlrCpuDisplay.cpp`、`PlrA829.cpp`、`payload.py` `PLR_A829_UC=1` 开关）。
- **离线验证**: `kernel.sh` 全绿；`AGXAccelerator` 168 槽 vtable（`0xfffffff007d8f880`）与 22G100 PAC discriminator 校验通过；`payload.py` / `mu.py` / `compile.sh` / `pack.py` 全绿。
- 归档复核时，R55 的真实提交回执、镜像哈希、内核哈希和采集长度一致。第 219、261、275 和 276 行记录根卷、SystemOS、Data 和共享缓存。该证据仅用于确认当次挂载。

### R54 — 抢占超时降级追踪与 Union 关机卸载修复（已实机验证）
- **Commit / Tag**: `7edf1c7` / `r54`
- **BOOT ID**: `501913530350224b`
- **`boot.img` SHA-256**: `10195e918ab5e31cdbf3d0f9a01f4f49de4fe10649166c5c78e9c1b2e926f70f`（184,717,312 B）
- **`kernel.macho` SHA-256**: `0a358de961942ded462aafa1a880744aecfa348f5f30863495b177d4cc9c8c80`
- **改动**: `plr-preemption-trace.patch` + `sched_preemption_disable_debug_mode=1`；`plr-union-shutdown.patch` 在 `vfs_unmountall(TRUE)` 跳过 `/` 上 union 挂载并恢复 `rootvnode`。
- **实机结果**: `worker-once.json` `exit_code: 0`、`capture-ended`、`227,002 B`、`ENXIO`；`PLR panel T300 try=3118 accepted=3118 rejected=0`；0 panic、0 `PLR pdt`、0 `work interval` 崩溃；电源键息/亮屏无残留、音量 +/- 正常；长按关机 3 个 APFS 卷均干净卸载到 0 并打印 `CPU halted`，但 30 秒后因无 PSCI `SYSTEM_OFF` 触发 `Halt/Restart Timed Out @IOPlatformExpert.cpp:884`（红米照片 `IMG_20261219_125823.jpg`）。用户反馈首次进 Hello 触控死锁（息屏再亮恢复），停在「iPhone 已进行部分设置」点击继续转圈。

### R53 — `CA_CLIENT` Work Interval、黑帧恢复与底部边缘加宽（已实机验证）
- **Commit / Tag**: `be97405` / `r53`
- **BOOT ID**: `648f8a0071e1272b`
- **`boot.img` SHA-256**: `dbd8cc026e3e746839dd26cf4200a90959f71134881423492d78ac7e82ce4786`（184,717,312 B）
- **`kernel.macho` SHA-256**: `83824b5a5151471cce605f4df780a7d8956d95db2ec7d51969cc6205345617ce`
- **改动**: `plr-work-interval-ca-client.patch` 对齐 22G100 `WORK_INTERVAL_TYPE_CA_CLIENT`；恢复 `blank=1` 空帧接受与纯黑填充；底部边缘阈值由 64 px 扩至 128 px（`2995`）。
- **实机结果**: `exit_code: 7`、`panic-observed`、`110,233 B`。照片 `IMG_20261219_122713.jpg` 确认简体中文国家地区界面；`try=479 accepted=479 rejected=0`；0 次 `work interval` 崩溃；16/16 边缘手势命中。随后在 `lsd` 映射 `csstore` 时命中 `DEVELOPMENT` 阈值 `preemption_disable.c:436`（6.34 ms > 6.25 ms）。

### R52 — `FromEdgeTip` 包装、紧凑触控报告与 SPMI 实体键（已实机验证）
- **Commit / Tag**: `67554c7` / `r52`
- **BOOT ID**: `4132e3b9d977db35`
- **`boot.img` SHA-256**: `508361f18b04a3942ed7f1faef69e757b2d39428bb9407ee08d2a7eea607a92d`（184,717,312 B）
- **`kernel.macho` SHA-256**: `0fc2c3517789964c2352302f03aefeb78de498a78e8ad09f1897142d79bc8469`
- **改动**: 新增 `PlrHidTouchReport.h` 紧凑 10 槽报告；`PlrTouchDevice.cpp` 包装 22G100 `IOHIDEventDriver::dispatchEvent` slot 198 注入 `kIOHIDDigitizerEventFromEdgeTip` (`0x800`)；新增 `PlrButtons.cpp` 只读 SPMI 监听电源/音量键。
- **实机结果**: `exit_code: 0`、`213,261 B`、`ENXIO`。成功上滑离开 Hello；电源/音量键生效；暴露 3 个问题：底部边缘阈值偏窄、22 次 `blank=1` 拒帧导致息屏残留、`SpringBoard` `Failed to create work interval` 软重启循环、关机 `vnode_rele_ext` panic（`vfs_subr.c:2688`，照片 `IMG_20261219_120813.jpg`）。

### R51 — 大核解锁、WC 写合并、电量计与代码清债（已实机验证）
- **Commit / Tag**: `3277206` / `r51`
- **BOOT ID**: `e084826a62981de1`
- **`boot.img` SHA-256**: `eb5cdb7365ed46076a123d4949a6b7917006c4254d38b80d5dc4e1c6c56f0196`（184,717,312 B）
- **`kernel.macho` SHA-256**: `de7631efb012a2c5b840a402b57f09827d7a774930557ba67c664fb60274c705`
- **实机结果**: `exit_code: 0`、`capture-ended`、`231,819 B`、`time-limit`（完整 900s 无 panic）。`plr-fb-wc=1` 单帧约 14.1–14.4 ms（较 R49 516.6 ms 快 ~36×），持续 ~50 FPS（`F36353`）；P 核 `cpu6/7` 正常参与调度与 IPI；`ace6t-battery=1` 读数 `39%` 与状态栏一致。遗留：Hello 背景灰、划不动、实体键无反应。

## R44–R50 摘要（详见 `work/full74/`）

| 轮次 | 参考文档 | 要点 |
|---|---|---|
| R50 | [`work/full74/READ-50.md`](../work/full74/READ-50.md) | 离线候选 `82f5e9074fafcfe9`，准备合入 `plr-fb-wc=1`、NFG8011B 电量计、`plr-keep-awake=1` |
| R49 | [`work/full74/REVIEW-49.md`](../work/full74/REVIEW-49.md) | 实发 `dfa2b4aabce4be5a`：8 核与 A829 2D 缩放跑通，看门狗 `stage=6`；因 nGnRnE 写屏慢（516.6 ms），F55 后停止提交 |
| R48 | [`work/full74/REVIEW-48.md`](../work/full74/REVIEW-48.md) | 实发 `e51b760fd43c93ab`：定位 `ArmCpu` 副核就绪判定竞态导致 `IOWatchdog` 未注册，PID 109 `watchdogd` SIGTRAP |
| R47 | [`work/full74/READ-47.md`](../work/full74/READ-47.md) | 离线准备 A829 缩放与 DPU 只读探针 |
| R46 | [`work/full74/REVIEW-46.md`](../work/full74/REVIEW-46.md) / [`HELLO-46.md`](../work/full74/HELLO-46.md) | 首次进 Hello 界面，记录早期 `SpringBoard` `addObject:nil` 与 `work interval` 崩溃 |
| R44–R45 | [`work/full74/READ-44.md`](../work/full74/READ-44.md) / [`REVIEW-44.md`](../work/full74/REVIEW-44.md) / [`REVIEW-45.md`](../work/full74/REVIEW-45.md) | APFS 三卷、看门狗与早期显示联调 |

更早轮次见 `work/full74/REVIEW-*.md` 与历史归档 [archive/gpt-handoff-r50/](archive/gpt-handoff-r50/README.md)（注意历史交接文档可能过时）。

## 当前遗留问题清单

1. **`SpringBoard pid=27` `LockedContentServices` `addObject:nil`**: 每次冷启触发一次 `SIGABRT`，随后 PID 313/384 正常拉起（未吞异常，待根因定位）。
2. **首次进 Hello 触控死锁**: R53/R54 需先按一次电源键息/亮屏恢复；R55 已前置 `DisplayIntegrated`/`Built-In` 属性，**待实机验证**。
3. **关机 `Halt/Restart Timed Out @IOPlatformExpert.cpp:884`**: R54 已修 APFS 卸载，R55 已接 PSCI `SYSTEM_OFF` (`0x84000008`)，**待实机验证**。
4. **Setup「保留部分设置并继续」无限转圈**: 因无 Wi-Fi/激活服务；R55 已加 `plr-skip-setup=1` 跳过向导，**待实机验证**。
5. **Turnip Stage 2 用户态未构建**: 本机 Intel Mac 缺 `iPhoneOS.sdk`、Mesa/`metal2vulkan`、`meson`/`ninja`/`glslangValidator`/`ld64.lld`/`bison >= 3.7`、Rust `1.98.0`；详见 [DEPENDENCIES.md](DEPENDENCIES.md) 与 [TURNIP.md](TURNIP.md)。
