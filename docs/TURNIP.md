# GPU / Metal 路线（Turnip Route A）

## 路线决定

已确认**先走 Route A（`AdrenoMetal + metal2vulkan + Mesa Turnip`）**，待稳定运行后再评估迁移至 Route B（`NativeMetal`）。

## Stage 1 — 内核 UserClient 与 12 槽运行时（R55 已合入并离线通过）

- **代码位置**：
  - [`port-full74/device/patches/xnu/plr-native-sandbox-grant.patch`](../port-full74/device/patches/xnu/plr-native-sandbox-grant.patch)：基于 `UniXNU zzw/zzwb + feb5612`，为带 `NativeSandboxGrantProcess` 属性的 GPU 服务放行 user client 与 `set_properties`（支持逗号列表和 `"*"`）。
  - [`port-full74/device/package/NativeAdrenoABI.h`](../port-full74/device/package/NativeAdrenoABI.h)：ABI v2（含 `NativeAdrenoParamsStatusPage = 32` 与 `NativeAdrenoSharedStatus`）。
  - [`port-full74/device/package/Ace6tA829Runtime.h`](../port-full74/device/package/Ace6tA829Runtime.h)：新增 `ace6t_a829_runtime_timestamp` 与 `ace6t_a829_runtime_error_text`。
  - [`port-full74/device/scripts/plr_a829.py`](../port-full74/device/scripts/plr_a829.py)：在隔离目录将 `UniXNU-ace6t` 升级为 **12 槽常驻 GMU 上下文**（`regions[22]` `0x0c000`、ASIDs `2..13`、`drainHfiMessages()`、`delay_for_interval` 退避），去除 iOS27 专有 `0x4148u` GOP handoff、`CLNT:` DT 写回与 CPU SCMI DVFS。
  - [`port-full74/device/package/PlrA829UserClient.cpp`](../port-full74/device/package/PlrA829UserClient.cpp)：发布 `NativeAdrenoGpuPublished` 与 `AGXAccelerator`（已通过 22G100 `IOAcceleratorES` 168 槽 vtable 与 PAC discriminator 校验）。
  - [`port-full74/device/package/PlrCpuDisplay.cpp`](../port-full74/device/package/PlrCpuDisplay.cpp) / [`PlrA829.cpp`](../port-full74/device/package/PlrA829.cpp)：严格维持**单一 `IOAcceleratorES` provider**；R55 默认使用 `NativeOfflineAccelerator` + 2D 缩放；传入 `PLR_A829_UC=1`（内核参数 `plr-a829-uc=1`）切换为 `AGXAccelerator`，失败自动回退离线 provider。

## Stage 2 — R57 已离线编译并验签

[构建脚本](../port-full74/device/scripts/build-plr-turnip.py) 的用户态目标为 `arm64e-apple-ios18.0`。依赖在 [manifest](../deps/manifest.json) 中固定。Mesa 为 `85fda3b3`，metal2vulkan 为 `87a869f7`，Adreno740 用户态 ABI 为 `18384cb4`，AdrenoPM4 为 `282606b5`。Metal 插件还需 AdrenoMetal `bfb49d4` 和 GopFramebuffer `96c1834`。板级同名 Adreno740 不能替换这里的用户态版本。

本次输入使用 `port-full74/UniXNU/scripts/data/adreno-compiler-inputs.json` 的 patches 数组顺序，共 36 个 Mesa 补丁。bootstrap 只拉取基础版本。准备时在独立构建副本中按数组顺序应用一遍，核对 39 个变化文件。不要对已有补丁的工作树重复应用。构建脚本在新暂存区加入 829 芯片匹配，给 metal2vulkan 的独立副本叠加 15 个补丁。

R57 以 4096 字节签名页签署 Turnip 和 Metal，两个 CDHash 进入 owner trustcache。D74 站点、缓存策略和共享模式都有变更。静态检查覆盖 23 个公共结构与方法 1–18。19、20 的 ABI 尚有分歧，保持关闭。

## Stage 3 — 等待运行证据

R57 的板级参数已包含 `plr-a829-uc=1`。主通路使用 0x4147，单独的 0x4148 扫描输出仍不支持。A829 缩放、GOP 拷贝与 backboardd 的 GPU 提交需分别记录。实测时区分接口调用、实际提交、完成以及屏幕可见画面，核对 SIGBUS 与撕裂。详见 [核验表](R57-RESULTS.md)。
