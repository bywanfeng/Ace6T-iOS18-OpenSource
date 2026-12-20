# R64 扬声器 · PLR110 / 22G100

**未实现/阻塞**。本轮不测外放。R64 的单线程 ADSP 路径已接入播放调度器，实机仍保持静音。固件签名、AMDB 成功回复和芯片可读均不能授予放音权限。没有连接手机，没有读取或修改本机持久化校准，没有新增实机结论。

## 已改待实机

- [PlrPlayback.hpp](../port-full74/device/package/PlrPlayback.hpp) 在同代次 FastRPC 和 AMDB 成功后，由 [Transport](../port-full74/device/package/PlrAdspTransport.hpp) 驱动。持有合法的播放所有权时，经真实 GLINK 发送 APM MAP、PRM 时钟、VI 和扬声器图共 21 条指令，逐次核对端口、token、结果与超时。VI 图的 START 成功仍需独立的实测 VI 活性。协议对照[同型号 Ace6tAdsp](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/blob/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c/board/package/Ace6tAdsp.cpp#L883-L1185) 和 [Linux q6prm](https://github.com/torvalds/linux/blob/master/sound/soc/qcom/qdsp6/q6prm.c)。参考板 IOVA 仅用作当前 ABI 的约束，仍须板级所有者独立提交并验证实际映射。时钟请求由 48 kHz 双声道每槽 32 位算出 3.072 MHz。
- PCM 沿用本工程 HAL、内核服务与环形缓冲区，首批预填三个 10 ms 周期，每个周期含 480 帧立体声，打包后为 2,880 字节。只映射三个独立 4 KiB 页，不包含后续页表。缓存清理后发送 44 字节 WRITE_V2，临时背压保留原票据。按 [AudioReach 数据面](https://github.com/torvalds/linux/blob/master/sound/soc/qcom/qdsp6/audioreach.h) 严格核对 32 字节 WRITE_DONE_V2，包含偏移、映射句柄、状态和未使用的元数据。乱序完成仍按原顺序归还。只有 basic OK、重复、过代或对错端口的应答均不能推进读指针。
- [PlrSpeakerProtection.hpp](../port-full74/device/package/PlrSpeakerProtection.hpp) 读取两路状态，验证地址、芯片版本、过温、欠压、过压、过流、时钟、TDM 和功放状态，要求独立热保护、看门狗与连续 VI。数据采集超过 10 ms 即拒绝。首次 PCM 交付成功前不使能任何一路。遇故障分别请求关闭两个地址，再对关闭失败请求双路复位，撤销 HAL，隔离 DMA 页直至所有者证明 DSP 静止。正常退出按扬声器、VI、解除映射、释放时钟逐项等回复。关断思路对照 [K90 双功放处理](https://github.com/iola1999/hackios-xnu-kernel/blob/4aae580f04c8a5e1f64b2a7086e73b7419b51e5e/xnu/files/bsd/dev/annibale/annibale_audio_amp.c#L972-L1027)。未移植该板寄存器写表、音量或校准参数。

## C.11 校准阻塞

1. 两路地址分别为 0x34 和 0x35。C.11 的 device/live.dts 给出每路下限 5,100 和上限 7,300 mΩ，原厂比较严格排除两个端点，名义值 6,000 mΩ。原厂 plr110-speaker-cal.bin 中 0x1800b941 的两个 Q16 字段均为 0x076666，约 7,400 mΩ。[同型号后置保护消息](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/blob/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c/board/package/Adsp/Ace6tSpeakerProtection.h) 的 0x1800b921 又含独立一份。两个位置都不能代替本机实际数据。仅在私有 Program 副本中按 APM 记录边界找到并同时改写两处。任何一处结构不匹配都拒绝。仅支持经验证的实例 0 双路共享一个 F0，仍需独立的频率限值。多频记录不能截断。
2. 本地 C.11 vendor_dlkm 的 oplus_audio_tfa98xx_v6.ko 长 425,672 字节，SHA-256 为 `2ad89706ef423571687a82f40c7789699fe1638646e67cbe384d0776cf49ae21`。tfa986x_tfa_status 在 0x1a0d4 检查 0x10 的位 1/2/3 置位且 4/5 清零，tfa_dev_mtp_get 在 0x17508 检查设备属性后可直接返回 0。公开 [OnePlus B16 对照](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/oplus/kernel/audio/codecs/tfa98xx-v6/tfa_dsp_v6.c#L289-L298) 将 9866 归入 OTP 设备，并有对应 [MTP 处理](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/oplus/kernel/audio/codecs/tfa98xx-v6/tfa_dsp_v6.c#L4375-L4388)。现有静音探测的 0xf3 不能作 Re25。仅新增状态读取，不切页、不清故障、不触发校准。
3. 本地 OTA 的 C.11 vendor 分区 SHA-256 为 `ec08924c8d818c9f5d33ffb79f2c5b93e3c795dec554c614bc3b6d5c143df52b`。只读解压确认 OplusSpeakerTfa98xx 的 getImpedanceFromFile、getImpedanceFromMtp、parseAndValidateReAndF0、validateReAndF0 和两条路径 `/mnt/vendor/persist/media/tfa_cali.bin`、`/mnt/vendor/persist/media/tfa_cali_f0.bin`。这些是原厂程序和常量的静态证据，不证明设备当前存在合格文件。没有打开真实 persist。缺同机同通道校准和来源证明、实际 SMMU/VMID 所有权、板级热保护、VI 实测回路及可验证的双路关断前，产品没有 PlaybackBoard 提供者。不能通过开机参数、默认数值、复制参考设备文件或硬编码应答解除静音。

### 原厂文件格式与负例

本地临时编译 [erofs-utils v1.9.4](https://github.com/erofs/erofs-utils/tree/v1.9.4) 的只读 dump，按文件路径从已核对 OTA 读取 vendor/lib64/libopluspal.so，共 1,525,496 字节，SHA-256 为 `7a7dac7ef21611276909e567e66a82d967e57e4c95e50db72484556f5285d9cd`。以下是该 ELF 的函数虚拟地址，仅用于版本核对。

| 函数 | C.11 静态证据 |
| --- | --- |
| init 0x116b78 | 0x116d40 或 0x116d50 调用 calibrationInfoInit 或 V2，再由 0x116d64 调用 updateCalibrationValue。 |
| updateCalibrationValue 0x1181b0 | 无对应 mixer 数据时按 dev_idx 查阻抗文件。0x118320 至 0x118358 严格排除上下限，再以左移 16 位并除以 1,000 生成 Q16。文件模式的 F0 使用 Q11，独立的 MTP 编码不能直接当作赫兹。 |
| extractCalibrationVal 0x11888c，storeCalibrationVal 0x120b7c | 文件模式均用 10 × index 定位。读函数 0x118974 与写函数 0x120d04 引用同一格式串 0x258f4，即 %10d。 |
| validateReAndF0 0x120648，payloadMultiCmd 0x121718 | Re25 和 F0 均使用开区间。单 F0 由每对中的偶数索引校验，按实例取值。多 F0 会改变命令长度。本工程现有消息格式仅承载一个 F0。 |

[PlrSpeakerProtection.hpp](../port-full74/device/package/PlrSpeakerProtection.hpp) 中的 calibration::decode 接入播放绑定及连续复核。回归用合成内存片段。按原厂写端格式接受两份右对齐十进制阻抗记录和一份频率记录，拒绝分代、混来源、符号、越界、重复或不匹配的通道、截断、多余数据及未知 F0 模式。该辅助程序不接受路径，也不读取设备。原始记录自身缺少硬件身份和时间证明，不能仅凭格式或数字正确授予使用权。合法来源和同一快照须由外部所有者另行证明。原厂还有 mixer 分支，实际手机选用的分支未验证。

## 回归与证据

从 R64 隔离根目录执行 `source env.sh` 后执行 `python3 -B tools/tests/r64/test-play.py`。依赖本机固定板源与固件缓存。ASan/UBSan 编译执行实际 HAL WriteMix、生成后的服务读写函数、两个 QcomGlink 实例和 GPR 编解码，使用内存 FIFO、合成音频和模拟 DSP/板级回调。覆盖所有 23 个控制步骤各自失败、背压、三页内容、乱序回复、单周期尾音、超时、DMA 失效、旧 HAL、坏句柄、重复 intent、双路保护及关断。主机夹具没有测量保护延时、实际扬声器或可闻音量。

- 校准端点测试在含端点的旧头触发断言。改为开区间后两路、两端及相邻值均符合原厂比较。合成文件的 277 个异常用例全部拒绝。四条真实 GLINK 发送占满远端 intent，随后通过正常 RX_DONE 恢复额度，不在测试中改写额度。另核对 108 次状态读取回调、116 次异常拒绝，模拟放音后出现 VI 或映射丢失、通道变更和超时四类故障。
- 在隔离根目录使用 `python3 -B tools/tests/r64/test-play-arm.py --recipe <plr-touch/build.json>`。前期单独检查以 R63 的 22G100 配方重新生成 R64 服务并编译，调用播放接口的独立对象 47,456 字节、服务 264,752 字节、GLINK 42,872 字节、GPR 11,120 字节，均无警告。四者经 ld -r 生成 64,984 字节可重定位对象，所有播放、GLINK 和 GPR 调用已解析。其余 223 个符号名在对应 R63 内核全局定义中均可查到。此次仅验证目标 ABI 和部分链接，独立调用文件不会装入生产内核，运行时依然缺板级提供者。

主目录最近实机 BOOT_ID、pending、touch-staged 均为 R62 `f4aff8b5186474d0`，SHA-256 为 `412623a6f89556627c36a141e290ff3117afc5164e6d133ba6fd7cacabb4f010`。R64 隔离目录开发起点 pending 为 R59 `9cd56ad020ba9e18`，整包和编译范围见[最终记录](R64-RESULTS.md)。依照主目录 docs/R62-DEVICE.md 的终态记录，本机快照位于 `~/Library/Application Support/Ace6T-iOS18/DeviceLogs/R62/f4aff8b5186474d0/terminal-20261220-112105-963771060/`，进入该目录运行 `shasum -a 256 -c SHA256SUMS`。USB 累计溢出、争用、传输丢失为 0、9,675、0 字节，OS 实际丢失未知。末次完整 FXUI 主机日本时间 10:51:59.606，设备回调单调时钟 1,000,888,464 微秒，主机单调时钟至末包相隔 1,737.457 秒。不能用用户态停更证明无故障。

## 最终版新增的保护与接线

1. 在单个工作线程内跑通 [控制和播放联合回归](../tools/tests/r64/test-dsp-play.py)。内存对端收到 54 帧，返回给应用处理器 128 帧。覆盖 17 个 FastRPC 请求、8 次反向访问、5 次 AMDB 操作、23 个映射、时钟及图命令、3 个 PCM 周期和 6 个收尾请求。HAL 完成计数从 0 到 480 再到 1440。没有向物理设备发送。单测以前允许同一轮中两个不同的内存预留记录进入发送。现在开始、处理中和回调入口均比较整份 64 字节收据。改变预留后不能复用旧映射。
2. 在播放绑定和运行中使用同一 C.11 格式解析器。校验来源、快照、启动代次、保留区标识、双路阻抗、F0 和频率界限。即便改后仍在允许范围，采样值与锁定记录不符也会关断。回调只复制由未来板级服务核验并固定在内存中的小记录。没有设备文件读取器或绕过来源核查的默认值。原始文件不能单独证明机身、通道对应和时效性。
3. 旧版合成输入下，所有 16 个管理状态都能通过准备检查，读取芯片 ID 失败后还可能残留有效值。现在逐路要求所有者给出的已核准准备态，拒绝关机、初始化和越界状态。夹具里的 6 只适用于夹具。启用后要求状态 9。原厂 C.11 的 9866 使用 0x12 低四位，不能照搬通用停止路径的 0x1433 字段。读失败使样本无效，POR 触发拒绝，不自行清位。参考[原厂状态分支](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/oplus/kernel/audio/codecs/tfa98xx-v6/tfa_init_v6.c#L895-L947)。
4. C.11 libopluspal.so 中 getSpkDamageStatus 即使锁存故障也可能返回 0。只解析已完成的组 0 PAL 回复，按第三字节的 0x02 和 0x04 锁存两路故障。该结果不代表实时电压电流反馈。单独验证两通道反馈帧号、采样时间和时钟，重复帧不能靠更新读取时间维持活性。沿用 10 ms 工程上限，未通过物理时序验证。关断回调返回后再分别读取两路控制和状态。单侧或双侧未静止时复位并隔离。实际回调仍须有界执行并负责确保两侧同步静音。支持代码不提供硬件时钟、看门狗或热保护。
5. [一加默认阻抗](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/oplus/kernel/audio/codecs/tfa98xx-v6/tfa98xx_v6.c#L6413-L6420)与[已完成校准的读回](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/oplus/kernel/audio/codecs/tfa98xx-v6/tfa_dsp_v6.c#L3800-L3850)用途不同。团队静态核对 C.11 ODM libtfa98xx.so，SHA-256 `b4193b895c564cf393b801636a346b001c295744f50570bd1b31238bfac83710`。原厂主动校准可能改变校准状态，本次没有调用。未使用其他手机数值。

可选的 C.11 OTA 复核依赖本机缓存与支持 --cat 的 dump.erofs。只读解析原厂软件，不读取手机。回归分别检查库内分支、所有 256 个可能的状态字节和实际播放保护消费路径。

```sh
source env.sh
work/venv/bin/python -B tools/tests/r64/test-play-origin.py --dump-erofs ../playback/ero
work/venv/bin/python -B tools/tests/r64/test-play-c11-monitor.py ../playback/ero
work/venv/bin/python -B tools/tests/r64/test-play.py
work/venv/bin/python -B tools/tests/r64/test-dsp-play.py
```
