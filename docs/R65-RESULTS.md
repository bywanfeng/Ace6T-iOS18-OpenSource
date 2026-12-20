# R65 · PLR110 C.11 原厂对照与离线候选

**该镜像没有引导过。** 最新实机仍为 R62。本轮只在运行中的 ColorOS A 槽完成无线调试及厂商驱动资料核对。无需插线或试音。无线调试按机主要求保留，使用已有授权的 Android TLS 通道。未切槽、刷写、拨号、改动校准或启动 Android 的采集、校准和功放。源码增量不含镜像、厂商文件及原始日志。

## 本轮取舍

| 项目 | 状态 | 这版有把握解决的范围 | 单轮把握 |
|---|---|---|---|
| 07 Wi-Fi 反复刷新 | 已改待实机 | 同连接、同代次、同名同频道、5 秒内命中时复用。真实空结果撤销匹配的过时命中。读取单个网络名失败不会扩大为全表 | 中。离线已复现，尚未证明列表每次跳动都来自同类请求 |
| 07 连接后无法上网 | 已改待实机 | 按 WCN7750 v1 标志拦截无效接收片段。沿用 R64 队列回收和租约配置修正 | 低。R62 取址后缺少网关、路由、DNS 和远端双向响应，另有网页子进程启动拒绝 |
| 01 GPU 与跟手性 | 已改待实机 | 将每个客户端自己持有并固定的物理页遍历移出公共提交锁，保留页表、失效、GMU 和围栏串行化 | 中等把握减少该锁竞争。解决整体卡顿的把握低 |
| 06 键盘及 Wi-Fi 页面操作 | 未验证 | 未找到设置主线程长等待的信号量持有者。本轮未改输入焦点 | 低。本轮不要求复测 |
| 15 外放 | 未实现/阻塞 | 只改校准文件读取和会话复核，功放静音 | 0%。本轮无需试音 |
| 08 录音、14 震动 | 未实现/阻塞 | 对照本机路由、器件和波形，未开启执行路径 | 0%。本轮无需复测 |

[无线、录音和震动细节及原厂源码](R65-PERIPHERALS.md) · [最终镜像清单](R65-checks.json)

04 设置行图标、深色模式软重启、蓝牙、指南针、基带没有新增实机通过。基带继续合并记录不读卡、短码无反应和无法外呼，仅被动观测。03 相机与放大器、手电筒保留 P3，密码和电池健康保留 P4。保留本地原文采集。新增 wlanlayout 只跟随既有周期记录，按代次、样本号验证，关机或换代时撤销旧视图。乱序、过大值、截断及日志正文引用均有拒绝对照。

## 旧版与候选的同输入对照

- 07 两种读取失败和超长 SSID 导致全频道扫描，3 次降至 0 次。定向空结果仍返回旧目标，1 次降至 0 次。同名定向扫描 4 次额外频道条目从 104 降至 0。误投散片及不可用包 7 降至 0。正常帧均为 7/7，缓冲均归还 14/14。尚缺多缓冲重组，旧链尾片消失时同环重连可能丢下一帧。R62 DHCP 完成后没有足够的用户态记录来判定断点。
- 01 使用真实暂存代码和主机模拟物理页，两版均遍历 3,670 页。持全局锁遍历 3,670 次降为 0 次。另一个客户端在前者挂起时能完成提交准备。分配失败后多记表命中、尾段计时大于总用时两项均从 1 降至 0。未创建锁及遍历中丢失设备均不发布页表。旧版 20 个重试场景和 564 项虚表校验通过。独立对象保留 14、5、6 个已有编译警告。
- 01 本机 Adreno 829 四件固件、17 档频率以及 GPU 和 HBP SPI 所查属性匹配。安卓系统报告 120 Hz 模式，但五组查询前后十条 SurfaceFlinger 首行均为 16,666,667 ns，未带逐帧时间。[AOSP 的统计实现](https://android.googlesource.com/platform/frameworks/native/+/refs/tags/android-17.0.0_r1/services/surfaceflinger/SurfaceFlinger.cpp#6731)与[本机系列 GPU 调频实现](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/qcom/opensource/graphics-kernel/adreno_gen8_hwsched.c#L1144-L1203)供对照。未改系统频率、触摸速率或软件刷新参数。R62 终态 413 个合格拖动间隔折合 52.52 次软件完成每秒。8.177 秒的一次长等待仍缺调用者，不能从锁实验推算真实 FPS。
- 15 R64 只收 10 字节 F0，本机文件为 20 字节。新增显式 C11SingleZeroTail 格式，限已独立确定的单频、实例 0、对应区间和严格十字节十进制零尾。快照完整保留 20 字节。模式、长度、内容、来源或代次变化必须失败。未授权状态下没有默认开关或硬编码校准。真实旧解码器拒绝原文件，新解码器在单频夹具中通过，核实两个 Q16 阻抗对及 Q11 频率。额外覆盖 2,550 个非标准尾字段。
- 15 三项具名读取与同机驱动静态路径吻合。默认阻抗、F0 控件和校准文件分别处理。校准文件在取证前后摘要一致，未探测有写入风险的 [FRES 节点](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/oplus/kernel/audio/codecs/tfa98xx-v6/tfa98xx_v6.c#L1592-L1620)。原版 PAL ARM64 指令离线回放验证 143 个格式负例、68 个边界、9 个组包、缺失 MIID 和配置变化。在单频启用实例 0 时生成 28 字节参数。掩码未使能该实例时为 12 字节。强制双频校验失败但仍能形成 32 字节参数。先启用多频再传入缺键或 false 可能保留先前的配置。不能靠文件尾零、控件数量或组包成功决定真实模式。
- 15 下一步须在同一原厂播放实例核准生效模式与来源。还缺 XNU 侧 FastRPC 和 PCM 两条 DMA 映射、VMID 归属与可撤销性，实时电压电流反馈、热保护、看门狗及双路关断读回。Android 的不同 DMA 组只能作硬件依据。

## 实包与边界

| 位置 | BOOT_ID | boot.img SHA-256 |
|---|---|---|
| 主树最近 iOS 实机、pending、touch-staged | `f4aff8b5186474d0` | `412623a6f89556627c36a141e290ff3117afc5164e6d133ba6fd7cacabb4f010` |
| R64 与 R65 隔离 pending，历史 R59 | `9cd56ad020ba9e18` | `b50970f7bc14c9c42a2fb094fe6e79ce3a86a12d238b05c6acea36417a7e7cfa` |
| R64 隔离 touch-staged | `5b4bb2b509bdb505` | `af4e6cd86afa75d3622d69e85432439f1bc2f2c80a62fe5eb4b8cba777e76431` |
| R65 隔离 touch-staged | `160eee43b59a87e4` | `174df8cd1cb20b9d8732dbb3b912978352ba3a3018e843f2acefe737636be016` |

采用原有 build-plr-r64.sh 离线构建链。旧检查输出的 R61 至 R64 是各层脚本名，版本按本轮编号和最终清单识别。R65 为 184,717,312 字节。反提的 DarwinBoot、附加包 116 项、8 个 CDHash、启动参数及日志程序通过校验。附加包 40,125,544 / 43,007,120 字节，内核无未解析符号。38 件、8,262 块为 RAM 对端离线回放。源码与工具摘要 101 项，另查 5 个生成文件。没有提交、实机采集或播放记录。检查了内核、附加包解压内容及最终镜像，未见两份原始校准文件的完整内容。

最新 iOS 现场位于本机 `~/Library/Application Support/Ace6T-iOS18/DeviceLogs/R62/f4aff8b5186474d0/terminal-20261220-112105-963771060/`。目录中执行 `shasum -a 256 -c SHA256SUMS`。22 项已验。USB 累计溢出、争用、传输丢字节分别为 0、9,675、0。OS 丢失未知。最后完整 FXUI 主机接收为日本时间 10:51:59.606，设备单调回调为 1,000,888,464 µs，至末包主机单调间隔 1,737.457 秒。未累加重复快照。Android 资料是原厂静态快照，缺连续播放、传感器流、触控采样和面板逐帧记录。

## 离线复核

在还原的 R65 源码根目录运行下列命令。新工具使用 Rust，原有内核 C++ 与构建脚本接口保留。例行测试需本机已有 Cargo 依赖。首条仅校验源码。后续命令仅限具备 R64、R65 全部本机材料的隔离目录。不要重新打包来确认旧镜像。

~~~sh
source env.sh
source "$HOME/.cargo/env"
export CARGO_TARGET_DIR="$(mktemp -d)"
v=tools/tests/r65/verify/Cargo.toml
cargo run --offline --locked --release --manifest-path "$v" --bin sources
~~~

~~~sh
bash tools/tests/r64/run.sh --local
cargo run --offline --locked --release --manifest-path "$v" | cmp - docs/R65-checks.json
export PLR_STOCK_OLD="$PWD/../../r64-scratch/isolated/port-full74/device/package"
cargo test --offline --locked --manifest-path tools/plr-stock/Cargo.toml
~~~

真实文件只留本机。向 [plr-stock](../tools/plr-stock/src/main.rs) 传入只读快照目录与单独固定的清单摘要。另见 [PAL 指令回放](../tools/tests/r65/pal-controls.rs)、[GPU 并发回归](../tools/tests/r65/gpu_gate.rs) 和 [Wi-Fi 对照](../tools/tests/r65/wifi.rs)。实机前必须按目标镜像另行确认。当前无需机主操作。
