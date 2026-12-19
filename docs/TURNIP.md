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
  - [`port-full74/device/package/PlrCpuDisplay.cpp`](../port-full74/device/package/PlrCpuDisplay.cpp) / [`PlrA829.cpp`](../port-full74/device/package/PlrA829.cpp)：严格维持**单一 `IOAcceleratorES` provider**；默认仍用 `NativeOfflineAccelerator` + 2D 缩放；传入 `PLR_A829_UC=1`（内核参数 `plr-a829-uc=1`）切换为 `AGXAccelerator`，失败自动回退离线 provider。

## Stage 2 — 用户态 Turnip / Metal Bundle（待建环境）

前置依赖缺口见 [DEPENDENCIES.md](DEPENDENCIES.md)。需完成：

1. 拉取 Mesa `85fda3b3`（应用 36 个补丁）与 `metal2vulkan` `87a869f7`。
2. 适配 `arm64e-apple-ios18.6` 目标编译 `libvulkan_freedreno.dylib` 与 `NativeAdrenoMetal.bundle`。
3. 使用 `--pagesize 4096` 做 ad-hoc 签名，并将 CDHash 写入 owner trustcache（`xnu-8796.101.5` 格式）。
4. 通过 `/System/Library/Extensions` union mount 暴露 `/private/var/ngpu/addons/NativeAdrenoMetal.{bundle,publish}`。
5. 配置 `PosterBoard` CI CPU 保护标志（`CI_ENABLE_METAL_GPU=0` 等），检查 `/Library/Wallpaper/Collections/Collections.plist`。

## Stage 3 — 联调与开启 `plr-a829-uc=1`

1. 在 Stage 2 bundle 就绪后，使用 `PLR_A829_UC=1` 构建并引导测试镜像。
2. 核对 `ACE6T_GPU user service published matches=1`、客户端 open/submit 日志、Hello 动态壁纸渲染与内存压力回收。
3. 稳定后再评估 Route B（`NativeMetal`）。
