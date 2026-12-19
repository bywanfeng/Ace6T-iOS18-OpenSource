# R57 录音机与内置麦克风

**录音仍未打通。** 原厂 PLR110 配置可导出麦克风 DSP 图和校准数据。当前板级实现只提供扬声器播放，未提供麦克风数据给 iOS。本轮没有启动手机、录制声音或把未验证的采集图装进主包。

## R56+ 的实际证据

- 对 `f32ca18d2e079845` 归档核对 boot.img、FAT 和载荷文件哈希后，读取其中的 NGPUADD2。该版本含 `audiomxd`、`voicememod` 的启动配置，未找到 `audio/`、`fw/adsp/` 文件和 `etc/logdump/processes.txt`。这些结论限于该版附加包。
- `work/full74/out/f32ca18d2e079845/xnu.log` 第 597 行出现 audiomxd PID 102，第 640–777 行有 5 次看门狗未收到回应，第 874–3536 行有 154 次成功回应，第 3547–3561 行进入系统关机，launchd 终止了 PID 102。xnu.log 和 live.log 都未匹配到 VoiceMemos 或 voicememod，两个文件包含相同的内核输出，次数不重复计入。进程回应看门狗无法证明 PCM 通路或音质。
- 只读检查 22G100 OS.raw.dmg 得到 `/private/var/staged_system_apps/VoiceMemos.app/VoiceMemos`，可执行文件长 3,116,320 字节，标识 `com.apple.VoiceMemos`，仅声明 `arm64`，无 SBAppTags。另一个 AppPlaceholders 包缺少可执行文件。真实 App 存在，仍缺用户态录音失败日志。

## 当前代码缺口

| 层 | 交叉检查 |
| --- | --- |
| HAL | `work/board/pinned/UniXNU-ace6t-ios27/board/hal/Ace6tAudioPlugIn.c` 第 306–307、508、519 行只列出输出流和 `WriteMix`。没有 `ReadInput` 回调。 |
| 内核 | 同目录树的 `package/Ace6tAudioAbi.h` 只有控制页和输出环，`Ace6tAudioService.cpp` 第 72–88 行仅处理输出映射及启停。 |
| DSP | `package/Ace6tAdsp.cpp` 第 377 行仅有共享内存写请求与完成。扬声器 VI 反馈用于保护，不能当作麦克风。 |
| 系统音频路由 | 22G100 的 `/Library/Audio/Tunings/AID8007/VAD/graph_configurations.plist` 含 32 项，其中 18 项名称含 mic。当前暂存的 AID0 文件只有 9 项 speaker 配置。原厂配置包括多麦克风索引与硬件特定处理，不能直接照搬。 |
| 其他输入 | 若以非合并挂载覆盖 `/System/Library/Audio/Plug-Ins/HAL`，原厂 BuiltinAudioPlugin、usbaudiodxpc、BTAudioHALPlugin、BasebandVoice 等会一并隐藏。USB、蓝牙、基带语音需要分开确认。 |

## 原厂采集图

原厂 ODM 文件位于 `work/r57-scratch/radio/odm-unpacked/etc`。工具使用本地 [AudioReach graphservices](https://github.com/AudioReach/audioreach-graphservices/tree/fd23d3f6eb060943ba637c819735cfc4f8d47934) 及固定版本的板级导出函数，仅读取 `acdbdata/acdb_cal.acdb`，没有修改上游源码。

- `device/live.dts` 第 29700–29720、30279–30310、30363、30377 行与 `device/components.txt` 第 25 行均指向 WCD9378，WCD939x TX 从机已禁用。激活的 TX 属于 VA SoundWire 主控。与 [Nuwa 参考实现](https://github.com/pubglite55/UniXNU-nuwa/blob/3a90d559b9b390a7382b094af158eec246d3623c/package/AudioProbe.cpp#L925-L1133) 的 WCD938x、AMIC3 和 SWR_MIC1 有硬件差异，禁止直接复制其寄存器写序列。
- `audio/audio_module_config_primary.xml` 第 233 行将底部内置麦克风作为默认输入，提供 16/24 位及多种声道配置。`resourcemanager.xml` 第 255 行的 PAL_DEVICE_IN_HANDSET_MIC 默认后端为 `CODEC_DMA-LPAIF_RXTX-TX-3`，48 kHz、24 位、双声道。`mixer_paths.xml` 第 400 行的 handset-mic 走 AMIC1、AMIC4，分别连接 ADC1、ADC3 和 SWR_MIC8、SWR_MIC0，进入 DEC0、DEC1。
- `usecaseKvManager.xml` 第 38、399 和 508 行给出低延迟 TX 与 RAW TX 的相同流键 `B1000000=B1000009`、默认麦克风设备键 `A3000000=A3000004`。依据这两个键，从同机 ACDB 取得设备子图 `b0000039` 和流子图 `b00000ce`。图长 1392 字节，初始校准长 784 字节。解析 APM 连接可以从 CODEC_DMA_SOURCE 实例 `43af` 走到共享内存读端 `4547`。
- 初始校准中 `0x08001017` 的格式是 48 kHz、16 位、单声道，和资源管理默认 24 位双声道不一致。缺少 `0x08001063` 接口参数，且图中有两个外部目标 `4021`、`4a31`。应先确认运行时格式覆盖、通道掩码与外部依赖。单次导出不能证明 ADSP 会成功打开该图。

## 复核命令

```sh
work/venv/bin/python -B tools/check-plr-mic.py --boot f32ca18d2e079845 \
  --export work/r57-scratch/camera/mic
work/venv/bin/python -B tools/check-plr-mic.py --require-input
```

第一条已通过。最终包 `6e1ef5e93d214c36` 已用 `--boot` 独立复核，音频目录 3 个文件、ADSP 目录 56 个文件。AID0 的 9 条路由中没有麦克风输入，HAL 仍缺采集实现。工具校验原始 ACDB、导出器、图和校准的 SHA-256，拒绝覆写内容不一致的现存输出。未使用 `--export` 时不导出文件。第二条在当前源码预期以状态 1 结束，表示缺少输入实现。默认检查和源码标记都不能替代实机录音验收。

## 下一步

1. 先验证板级 SoundWire 枚举、WCD9378 供电与采集端口，核对实际采样格式，再连接 TX3 子图。复用 Nuwa 的协议层思路，替换硬编码子图和实例 ID。
2. 独立维护输入 DMA 缓冲，验证每个 `0x0400100B` 读请求与对应 `0x05001005` 完成消息的 token、地址、长度、时间戳和错误码。真实采集就绪后才向 HAL 发布输入流，保留正常录音授权与隐私提示。没有有效数据时明确返回未就绪。
3. 仅在允许的录音测试中收集实际路由、成功周期、溢出、间断、静音状态和峰值等统计，检查停止后不再采集。需要同时验证播放和将录制内容回放的效果，并核对同一 BOOT ID 的 VoiceMemos、voicememod、audiomxd、mediaserverd 日志。
