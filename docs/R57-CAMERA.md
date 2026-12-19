# R57 相机、手电筒和测距仪

本轮只做离线构建。已补相机服务、D74 配置和照明控制通路。**相机采集尚未实现，默认内核禁止写灯，测距仪闪退尚未定位。** 任何 App 图标或前后摄是否出现，都需要同一版本的实机结果。

## R56+ 证据

- 设备日志 `work/full74/out/f32ca18d2e079845/xnu.log` 第 714–715 行显示 `cameracaptured` 打开 GPU 客户端。没有帧、传感器或手电筒操作成功的证据。
- 该文件第 1143–1157 行记录 SpringBoard PID 27 收到 SIGABRT，栈中有 `0x2724e3a1c`，异常为 `-[__NSSetM addObject:]: object cannot be nil`。交接报告将该帧对应到 LockedContentServices，怀疑应用占位符与正式插件注册时序冲突。后面的 Camera 扩展 AMFI 提示是非致命提示，且发生在新 SpringBoard 启动之后。现有日志无法证明具体哪个扩展返回了空值，也不能用此解释后续所有 SIGKILL。
- 只读检查 22G100 `OS.raw.dmg` 时在 `/private/var/staged_system_apps` 找到 Camera.app 和 Measure.app。Camera 的 `SBAppTags` 含 `still-camera`，`/System/Library/AppPlaceholders` 另有 Camera 占位包。Measure 的 `SBAppTags` 含 `arkit`，`UIRequiredDeviceCapabilities` 含 `arkit` 和 `arm64`。R56+ 的 xnu.log、live.log 未找到匹配 Measure 或 ARKit 的异常栈。
- 主线在 ADT 生成时增加 `/arm-io/isp` 的前后摄属性和 `/product/camera/flash`。本服务使用平台提供者，不重复创建 ADT 节点。占位包处理、挂载、主包及引导参数由主线构建另行验证。

## 具体实现

1. `port-full74/device/package/PlrCameraService.cpp` 通过 `plr_camera_probe()` 延迟注册 `AppleH13CamIn`。仅在 `plr-camera=1` 时执行，检测到同名元类时跳过，避免重复注册。公开 `PLRSensorStreaming=false`。服务只接受 cameracaptured、mediaserverd 的单键整数 `TorchMilliAmp`，PMIC 操作经工作循环串行执行。
2. `port-full74/device/scripts/build-plr-camera.py` 校验 [UniXNU-nuwa 3a90d55](https://github.com/pubglite55/UniXNU-nuwa/tree/3a90d559b9b390a7382b094af158eec246d3623c) 的 HAL、像素枚举、配置和清理脚本四项 SHA-256。通过 `plr_apfs_ro.py` 提取 D74 全部 13 份 plist。只保留后置、前置、麦克风三个设备条目，移除多摄及深度设备，关闭缺少后端的静态摄影闪光。前后摄的兼容 ID 分别为 `0x0714`、`0x0803`，由处理后的 D74 plist 生成 14 / 12 个格式，包含 SensorCrop 和 FES 尺寸。这些 ID 与格式是 iOS 配置，未检测到手机物理传感器。
3. `port-full74/device/scripts/plr_camera_patch.py` 在内存中改写副本，保留 22G100 FigCaptureDevice / Stream ABI。移除 Nuwa 单色填帧、帧元数据生成、定时器和运行时方法替换。无物理采集后端时启动流、拍照请求和附加帧元数据均返回不支持。配置文件 `vcp_hevc.cfg` 与插件一起放置，未启用强制编码器替换。
4. `PlrCameraTorch.h` 在设备或后置流上将有限数值 `TorchLevel` 映射为 0–300 mA，非零步长 10 mA。读取 `TorchAvailable` 时核对服务和私有 IOKit 导出存在，无法写入时返回不支持。没有伪造灯光色温、光束宽度、相机帧或测距数据。
5. `PlrFlash.cpp`、`PlrFlash.h` 和 `PlrFlashCore.h` 依据 `device/live.dts` 第 14284–14305 和 14949–14973 行的 v8 地址与 PM8550 `led-0`。实际 PLR110 [板级源码](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/tree/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c/board/package) 的 `PeripheralIO.h` 和 `Ace6tTouchDma.cpp` 使用观察窗口步长 `0x20` 和写窗口步长 `0x200`，与交接建议的两个 `0x1000` 冲突。R56+ 日志第 758 行显示 arbiter `0x80000001`，按键 APID 578、614。灯光对应的 APID 和写通路仍待实机验证。
6. 默认仅发送观察窗口读取命令，禁止映射灯光写窗口。只有显式测试配置 `plr-torch=1` 才允许映射。任何启动配置都不会主动点灯。型号、唯一 PPID `0x1ee`、EE0 所有权、外设 `0x18/0x07`、空闲状态和故障寄存器均须通过，单次事务最多轮询 1000 次、每次 1 µs。按 [Linux Qualcomm 四通道寄存器定义](https://github.com/torvalds/linux/blob/master/drivers/leds/flash/leds-qcom-flash.c) 将通道限制为 0 和 3，合计上限 300 mA，保留其余位，逐笔读回。关闭时清通道、模块和 strobe 位。错误触发尽力关断并锁定。测试照明设 900 ms 软件超时，并配置 1 秒硬件计时器，其在该板 torch 模式下的实际行为待验证，尚不支持连续手电筒。

## 离线核验

在仓库根目录运行以下命令即可独立构建用户态插件和 D74 配置。

```sh
work/venv/bin/python -B port-full74/device/scripts/build-plr-camera.py --output work/r57-scratch/camera/stage
```

- 默认输出位于 `work/full74/addon-stage/`，其中 `camera/H13ISP.mediacapture` 为 0755，`camera/vcp_hevc.cfg` 和 `camera-d74/*.plist` 为 0644。两个目录分别对应非合并覆盖 `/System/Library/MediaCapture` 和 `/System/Library/PrivateFrameworks/CMCapture.framework/D74`。
- 独立构建与正式暂存区两次产出的 CDHash 相同，详见 `camera-trust.json` 的 `cdhashes` 字典。已重算 15 份文件 SHA-256。插件为 arm64e，签名页 4096 字节，严格验签通过，导出 `H13ISPCaptureDeviceCreate` 和 `ISPCaptureDeviceCreate`。
- 内核两份 C++ 按已有 22G100 XNU 的 `IOPlatformExpert.cpo.json` 配方编译到临时目录，使用 `-Werror` 通过。临时目录 `work/r57-scratch/camera/` 包含 `compile.py` 及模拟寄存器测试 `test-flash.cpp`、`Ace6tSmemBus.h`。ASan/UBSan 测试通过 13 种探测阻断条件、321 个电流输入、10 个写故障点、33 个读故障点及运行中所有权和故障检查。模拟只能验证访问顺序与分支。测试已保留在 [回归目录](../tools/tests/r57/run.sh)，可运行 `bash tools/tests/r57/run.sh` 复核。最终包 `6e1ef5e93d214c36` 含插件与配置，未启用 `plr-torch=1`。

## 实机验收缺口

- 先核对 `PLR camera AppleH13CamIn published`、`PLR torch PM8550`、`PLR addon camera config` 和 `PLR addon camera HAL` 日志。服务注册、挂载成功以及磁盘签名通过仍不能证明系统从共享缓存之外加载了插件。应看到 `plr-camera-hal` 记录的工厂入口被调用。
- 分开记录 Camera.app 与手电筒图标是否恢复、应用是否能打开、PMIC 探测结果和是否有真实光输出。未核实 APID、热保护和关断前保持默认禁写。
- 真正预览与拍照还缺 CCI/GENI 探测、供电和时钟、CSI/ISP、缓冲区及时间戳。测距仪还需匹配的传感器融合、相机标定和 ARKit 支持。先获取 Measure 进程退出原因与 ARKit 日志。现有补丁不能证明测距可用。
