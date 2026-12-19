# Ace 6T R57 离线交付与实机验收

2026-12-19 JST · PLR110 / D74AP / iOS 18.6.2 (22G100) · 构建基于 `20ea21c` 的工作区，R57 集成提交为 `21fe01e`。

**R57 已生成可供临时启动的候选镜像，尚未在手机上启动。** 当前没有任何一项用户报告的故障通过 R57 真机验收。[检查快照](R57-checks.json) 区分了 R56+ 归档、R57 打包内容和空缺的运行数据。实机验收后应另存记录，保留这份首次打包快照。

| 项目 | 已核对的值 |
| --- | --- |
| 上次实机版本及 `out/pending` | `f32ca18d2e079845`，保持原值 |
| R57 的 `out/touch-staged` | `6e1ef5e93d214c36`，归档时的指针 |
| 文件 | 本机 `work/full74/out/6e1ef5e93d214c36/boot.img`，184,717,312 字节 |
| SHA-256 | `76f2781d11900f717b15760a54ca40f824cf91cec6ac16158d3c2895c325c49e` |
| 附加包 | 115 个文件，压缩后 40,088,296 字节，上限 43,007,120，余 2,918,824 |
| 启动和签名 | 引导参数 807 字节，3 个信任缓存模块，7 个可执行文件和 1 份启动配置分离签名，合计 8 个新增 CDHash |

## 其他工作区如何审计

从 `20ea21c` 起查看变更，可分别审查内核布局与时基、A829 与 Metal、相机与运动、Wi-Fi 与 ADSP、补齐的卷管理源码、集成打包以及日志工具。旧版和新包的可比信息见 [检查快照](R57-checks.json)。[系统卷指南](D74AP-VOLUMES.md) 说明 R55 至 R57 使用的同批传输文件。

标准 Python 3.11+ 和 Git 即可执行下列检查。它们核对仓库文件与记录的一致性、媒体槽表和模拟日志回放。复算镜像和设备日志摘要仍需取得相同的本地归档。

```sh
git log --reverse --oneline 20ea21c..HEAD
python3 -B tools/tests/r57/test-source.py
python3 -B tools/tests/r57/test-watch.py
```

R57 打包后将三个本机测试标识从共享 board.toml 移到忽略的本机配置。对照原构建的归档，保留本机配置时，解析后的 TOML 一致，固定测试输入并忽略随机种子后生成的 ADT 一致。未配置这些字段的干净副本也能生成设备树。启动编号、时间、随机种子和本机输入均可能变化，不能期待新构建与旧镜像逐字节相同。

## 旧版的实际故障

使用本机 `work/full74/out/f32ca18d2e079845/xnu.log` 统计事件，只用同目录的 `live.log` 给相同 PID 配时间。已核对提交回执、镜像、内核、非模拟运行标志与采集长度，两个文件里的同一事件只计一次。

- 从 16:56:42.888 到 17:07:27.646，`backboardd` 共 12 次因 SIGBUS 退出，11 个间隔最短 26.905 秒，中位 53.807 秒，最长 133.799 秒。与约每分钟一次的界面重启相符。缺少此前 3–5 分钟那版同口径采集，无法精确计算恶化倍数。
- 首次 PID 61 的去滑移 PC 为 `0x20cf92114`，对应 `__platform_bzero+0x54`。此前有 4 条 DC ZVA 模拟记录。只有这一次留下可定位 PC，其余 11 次的根因待查。另有一次 SpringBoard 在 LockedContentServices 附近因向集合加入 nil 而中止，尚无法归因到某一个插件。
- 66 行 `ACE6T_GPU method=0 error=e00002c7`，没有采到 backboardd 的提交成功记录。旧日志里的 4 次 A829 缩放只说明内核显示路径有工作。第 1、16、64、512 帧的准备、拷贝、总用时中位数为 8.951、5.408、14.978 ms。四帧采样不足以反推刷新率。
- Wi-Fi 看门狗服务名未注册，旧 ADT 未满足 wifid 启动条件。驱动等待第 15 帧的 90 秒期限早于实际显示进度。CommCenter 的 156 次看门狗响应不能证明存在可用 SIM 或基带连接。

## 按问题复核

| 用户可见问题 | R57 已集成或确认的缺口 | 同一镜像的实机判据 |
| --- | --- | --- |
| 一分钟软重启 | 调整 RT 内存属性、映射同步及 DC ZVA 寄存器处理。保留看门狗，增加重复 SIGBUS 的 PC 和滑移量采样 | 进入桌面后连续交互至少 10 分钟。对照退出信号、PID、采集连续性和屏幕，记录空闲与滚动时是否重启 |
| 卡顿、横向花屏 | 已重编 Turnip 和 Metal，适配 829、D74 与共享方式 2/3，限制状态页权限。仅在每页缓存属性满足条件时跳过整帧刷新。独立 Metal 扫描输出接口仍缺，保留原 A829 缩放和 GOP 拷贝 | 观察 backboardd 的实际提交、错误方法号、同步及拷贝耗时，并对照同场景滚动、颜色、撕裂和可见帧率 |
| Wi-Fi 无法使用 | 加入 wlan 节点，解除显示等待，调整 ADSP 与 WPSS 启动顺序，适配扫描、关联事件、接口命名和系统 DHCP。按固件容量最多被动扫描 26 个信道 | 依次核验扫描到真实热点、WPA2 关联、匹配的 DHCP 四步交换、有效租约和实际数据收发。开关变亮不能单独判定通过 |
| SIM、`*#06#`、电话 | [蜂窝核查](R57-CELLULAR.md) 已校验原厂固件分片和本板配置。缺 MPSS 传输、UIM 和语音链路。包内无 baseband 节点，预计仍选非蜂窝配置 | 本版不预期恢复。后续先验证基带服务、UIM 真实卡状态，再单独验证短码显示和授权的正常通话。不采集号码、设备标识或卡号 |
| 设置图标、壁纸 | 加入 D74 壁纸资源、图标服务渲染选项和原系统资源可见性日志。52 个应用挂载成功后才遮盖重复占位包 | 分别查看桌面设置图标、设置内部列表、相机入口和壁纸，核对资源打开与解码错误 |
| 电池统计图 | [电源核查](R57-POWER.md) 确认旧版能读电量。补容量与电源状态属性、回读和进程采样。旧时间落后约 73 小时，启动时以打包时间作下限，不改 RTC | 看当前时间、电量变化、PowerLog 真实历史分桶和统计图。检查旧版曾出现的高 CPU。RAM 数据卷跨启动历史不保证保留 |
| 扬声器无声 | 已加入低地址音频堆、ADSP 固件、TFA4 配置、5 份 ACDB、AID0 和输出 HAL，功放使用带保护的模式 6，未设开机测试音。临时覆盖 HAL 目录会遮盖原生基带语音、USB 和蓝牙音频插件 | 核对功放返回、HAL 写入和非零信号，再用低音量实际听音。功放或路由失败时保留错误记录 |
| 录音机 | [麦克风核查](R57-MIC.md) 确认 WCD9378 采集、输入 DMA 和 HAL ReadInput 均未打通，AID0 没有输入路由 | 本版不预期能录音。后续需在正常授权下录制、停止并回放真实声音 |
| 相机消失、手电筒消失 | [相机与照明](R57-CAMERA.md) 含 H13 插件、13 份 D74 配置和服务。无传感器采集，`streaming=0`。因灯光地址、热保护及关断仍需核实，未启用 `plr-torch=1` | 分开记录图标、插件入口、相机启动、PMIC 只读探测。此包不能拍照或点灯 |
| 指南针、测距仪闪退 | [运动传感器](R57-MOTION.md) 接入 SNS、三轴样本解析与 HID。新增 Measure 退出诊断。缺物理相机流、标定和 AR 链路 | 核对三个传感器真实样本和方向变化。单独收集 Measure 异常栈，仍不能宣称可测距 |
| 亮度、蓝牙 | 异步 DCS 亮度控制已编入。蓝牙只做固件及设备树准备，缺 HCI | 核对亮度滑块是否改变真实亮度并且没有花屏。蓝牙尚不能验收 |

与交接草案有几处差异。22G100 的 `mapClientMemory64` 无法以虚方法覆盖，补丁限定在 AGX 用户客户端的实际入口。现有清零使用受检查的 `copyout`，保留这条路径以避免额外物理别名。未开放有 ABI 冲突的方法 19/20。RAM 卷只模拟部分数据保护属性，不提供真实硬件加密。未禁用看门狗，未伪造传感器、相机帧、激活状态和电池历史。

## 可复核的检查

构建依次经过 `kernel.sh` 的 build、verify、verify-collection、check-layout、loader，再生成 payload、DarwinBoot、Mu 和主镜像。使用 `PLR_TOUCH_IMAGE=1 PLR_STAGE_ONLY=1` 仅暂存。原生内核无未解析符号，集合缺项和桩函数均为 0。布局测试接受 2 项、拒绝 18 项，加载器另拒绝 8 个错误样本。构建保留部分类型转换警告。仓库全量 `git diff --check` 仍报告交接前 `plr-fileset-layout.patch` 的第 40、41、67 行空白，已与改动前备份逐字节比对。

以下命令在仓库根目录执行，依赖 [本机输入](DEPENDENCIES.md)。`run.sh` 使用已构建的内核和 Turnip 暂存目录，`test-image.py` 还需要同批的 `addon-stage` 与 `plr110.gpuaddon`。镜像检查针对当前 `touch-staged`，重新打包后应先核对编号。

```sh
python3 -B tools/gen-manifest.py --check
bash tools/tests/r57/run.sh
work/venv/bin/python -B tools/tests/r57/test-image.py
work/venv/bin/python -B port-full74/device/scripts/plr_motion.py --self-test
work/venv/bin/python -B tools/check-plr-run.py f32ca18d2e079845 6e1ef5e93d214c36
work/venv/bin/python -B tools/check-plr-cellular.py 6e1ef5e93d214c36
work/venv/bin/python -B tools/check-plr-mpss.py --current-target
work/venv/bin/python -B tools/check-plr-power.py 6e1ef5e93d214c36
work/venv/bin/python -B tools/check-plr-mic.py --boot 6e1ef5e93d214c36
```

- 打包时清单 51 项匹配。审计时纳入 4 个独立的 Turnip 路径，再次检查 55 个 HEAD 均匹配。直接从 boot.img 提取 5 个 FAT 文件，核对镜像、启动配置、文件哈希、信任缓存、签名和附加包，内存中破坏压缩流的反例被拒绝。
- GPU 主机检查通过 23 个共享结构和方法 1–18。Wi-Fi 通过 66 项扫描检查、26 个唯一信道、4,097 种传输额度、DHCP 匹配和错误输入测试。
- 模拟验证 3,515 个亮度值、灯光 13 种阻断条件与 43 个读写故障点。运动路径通过 303 个模拟样本、50,000 组向量转换和变异测试、3 种 HID 描述符解析。
- 用户态日志配置含 41 个进程，每秒限流 60 行。主机回放收到 120/120 条模拟记录，覆盖过滤、分行、截断和跨启动切换。手机到 Mac 的 USB CDC 链路仍需实测，日志可能被限流。

## 实机交接

实机临时启动需要用户另行明确批准对应的 BOOT ID。本次未连接或操作手机，未更改 ColorOS、A 槽、用户数据或分区。

```sh
python3 tools/watch-ios-log.py
python3 tools/watch-ios-log.py --boot 6e1ef5e93d214c36 --proc backboardd,SpringBoard,wifid,configd
```

查看器只跟随采集器写入的本地文件。默认跟随 `pending`，目前仍是 R56+。指定 R57 编号时，采集文件生成前会等待。首先确认新编号、内核及 FXLOG 连续输出，再开展上表中的交互验收。退出时确认能回到 ColorOS，保存本次采集及未通过项。
