# R63 · P0 R61-15 · 设备无声音

**未实现/阻塞。** 扬声器保持静音，出声把握 **0%**。**No test needed this round**。没有给音频域交付物理页，没有启用 DMA、模拟应答、使能功放或公布可播放的 HAL 输出。录音、通话语音另需各自的采集与路由。本文只描述 PLR110、D74AP、22G100 的音频改动与回归，R63 实包身份以主协调反提结果为准。

## R62 实机依据

[R62-AUDIO](R62-AUDIO.md) 写于提交前。后来的主工作区原件表明 `f4aff8b5186474d0` 已启动，镜像 SHA-256 为 `412623a6f89556627c36a141e290ff3117afc5164e6d133ba6fd7cacabb4f010`。主工作区当时的 `pending`、`touch-staged` 均为这个编号。R62 隔离副本中的 `pending=9cd56ad020ba9e18` 不代表那次实机。核验使用本机最终快照。

```sh
cd "$HOME/Library/Application Support/Ace6T-iOS18/DeviceLogs/R62/f4aff8b5186474d0/terminal-20261220-112105-963771060"
shasum -a 256 -c SHA256SUMS
```

- 完整校验通过。主流文件共 963,771,060 字节，SHA-256 为 `4b62b7ca9c587a4474e63a7ba2b2a4b81267e1628e8e004f9ce382640f556ae6`。仅统计该原件，未累加早期快照或 live.log。
- 主机接收时间为日本时间 10:41:47.761 至 11:20:57.009。最后一行 FXUI 的首字节在 10:51:59.606 到达，设备字段 `us=1000888464`。其后主机单调时钟跨度 1,737.457 秒，墙钟跨度 1,737.403 秒。USB 末次累计损失为溢出 0、争用 9,675、传输 0 字节。R62 没有 `PLR osloss` 计数，系统丢失消息数未知。解码器记载格式错误 81、不完整 16、孤片 50。缺失时段不能推断进程正常。
- APM 发送 2 次、超时 1 次、应答 1 次，`step=5`。FastRPC 通道已上线，3 MiB 堆描述符合范围要求，`rc=45 assign=0 audio_dma=0 play=0` 来自当前配置的 ENOTSUP。五个本地文件的 133 项参数编码成 17 个包，最大 3,952 字节。设备相对时间 1、53、250、1,004、3,004、10,003 毫秒的六条记录均为 `online=3 gpr=4096 tx40=0`，未见 30 秒记录。R62 未申请接收缓冲，无法从这些记录判定对端主动拒绝了请求。

## 本轮实际改动

| 范围 | 实现与边界 |
| --- | --- |
| 已改待实机 · EFI 保留与交接 | [darwin.py](../work/full74/darwin.py) 和 [PlrAudioFirmware.h](../port-full74/device/package/PlrAudioFirmware.h) 保留原 3 MiB AudioPdHeap 路径，另申请可选的 211 页、844 KiB，均限制在本机 DXE 可用窗口。按 16 KiB 对齐后预留 FastRPC 198 页，偏移 200 页处预留 PCM 6 页。含表页、对齐和空余页。此布局不代表已经建立 DSP 页表。 |
| 已改待实机 · 归属检查 | [PlrAudioLease.h](../port-full74/device/package/PlrAudioLease.h) 逐页检查当前 EFI key 对应的原始与最终描述符连续覆盖，要求保留类型、WB、无只读及运行时标记。核对 XNU、显示、USB 历史区和 40 段卷/隔离区。对候选页用 ARM 地址翻译检查当前 CPU 写映射与属性，通过后才清零并清理新池缓存。异常地址释放申请，正常交接页面在本次启动期间保留。缺少新槽位、分配失败或覆盖不完整会关闭新音频路径，不改变卷接纳结果。 |
| 已改待实机 · 同轮绑定 | 加载器只在 ExitBootServices 成功后填入唯一的 `/chosen/plr-audio-reservation` 64 字节零占位。失败后重取映射时重新计算。卷校验成功后，[PlrBootLease.inc](../port-full74/device/package/PlrBootLease.inc) 调用 [plr_audio_boot](../port-full74/device/package/PlrAudioRuntime.hpp)，检查 epoch、key、CRC、ADT 原堆、各段隔离及 XNU 页是否仍在使用。CRC 用于检查误传。该流程未验证外部总线主设备、VMID 或 SMMU 的实际归属。 |
| 已改待实机 · 申请远端缓冲 | [plr_audio.py](../port-full74/device/scripts/plr_audio.py) 在原有 ADSP 工作线程核对两片功放 AMPE 关闭，先释放 WPSS，再读本机 TFA 配置与 ACDB。满足本轮预留、APM、运动通道和保护配置条件才让 [PlrAudioIntent.inc](../port-full74/device/package/PlrAudioIntent.inc) 发送一次 8 字节的 GLINK RX_INTENT_REQ，申请至少 40 字节的 FastRPC 接收缓冲。已有缓冲则跳过，FIFO 暂满沿用原有轮询，设备单调时间限 2 秒。ACK 与实际可用缓冲分别确认。拒绝、超时、断链或重复 ID 不可推进。未发送 FastRPC 业务数据，也未修改 MPSS、Wi-Fi 的传输布局。 |
| 已改待实机 · 控制顺序 | [PlrAudioControl.hpp](../port-full74/device/package/PlrAudioControl.hpp) 固定 608 字节 TFA 配置、两组共 100 项寄存器掩码与 CRC，禁止通过配置改变电源、复位或 AMPE 位。实际工作线程将 17 个 GPR 包与 VI、扬声器各自 PREPARE 和 START 共 21 条命令保存在 AP 内存。发送后确认、按代次和令牌校验基本应答、超时及 VI 失败中止只在主机回归执行。设备侧止于 Staged，不发送图命令。 |

`PLR areserve v1` 的 flags 全齐为 31，bound、disjoint、outside 须同时为 1。`PLR aprotect v1` 的 profile 仅代表配置合法。`PLR aintent v1` 中 state 0 至 7 依次为未启动、等待 FIFO、等待远端、可用、拒绝、超时、断链、非法。asked 为成功入队的缓冲请求数。既有 `acredit sent=0` 只涵盖业务数据，不能代替 asked，也不能代替任何图执行或出声证据。

## 复测

在 R63 隔离工程根目录运行。依赖固定板级包和本机 C.11 缓存。仅在临时目录编译。

```sh
source env.sh
python3 -B tools/tests/r63/test-audio-efi.py
python3 -B tools/tests/r63/test-audio.py
python3 -B tools/tests/r63/test-audio-worker.py
python3 -B tools/tests/r61/test-audio.py --local
python3 -B tools/tests/r62/test-audio.py
```

- ASan、UBSan 运行生成版 ADT 解析器、实际分配与盖章函数。20 组内存条件涵盖失败归还、跨段覆盖、缺页、重复、原始或最终类型错误、地址溢出、USB 与第 40 项重叠、CPU 映射失败。验证缺失或重复占位、旧 key 和回执 64 个字节分别损坏。BootServices 与 CPU 地址翻译使用记录式主机回调。ARM 翻译指令只做了交叉编译。
- XNU 接收函数和实际 progress 挂钩接入合成 DT 与 VM 输入。正常场景逐个检查 979 个 4 KiB 页位置，含同一 16 KiB VM 页内的多个位置。页仍占用、堆不匹配、回执无效和卷重叠均未发出控制请求。
- 使用生成的 GLINK 和固定 GPR 编解码器。被动观察 10 秒仍无请求，新增流程正确发送 8 字节，满 FIFO 释放后仅发送一次。覆盖拒绝、只有 ACK、过期、39 字节、已有缓冲、忙、重复和 CLOSE。逐一损坏 608 个配置字节均拒绝。21 条控制顺序使用真实 C.11 文件和合成回复，验证同代令牌、旧回复、重复、截短、VI 错误与超时。
- 生成版工作线程联测实际执行入口条件、保护配置、WPSS 释放、五个文件读取和 31 秒合成时间轮询。有效夹具只发出一条 8 字节请求，250 毫秒插入远端 ACK 与真实编码的 INTENT 后转入可用。旧 key、仅传感器和损坏配置三个对照均发送 0 字节。这里的 8 字节只统计新增 GLINK 控制路径，未运行硬件初始化。
- 兼容回归覆盖 33 组历史 GLINK、原 HAL WriteMix、三段 480 帧 PCM、环回、重启、ACDB 拆包。独立交叉编译 DarwinBoot AArch64 COFF 及 arm64e iOS 18.6 的 PlrVolumeProvider、QcomGlink、Ace6tAdsp。ADSP 对象有 15 条既有警告。新代码在整包的实际归档、对象、EFI 和内核定位由 [R63 镜像检查](../tools/tests/r63/test-image.py) 独立核验。

## 尚未具备的硬件条件

下一步须取得本机同轮最终页面归属、SMMU 流和上下文空闲证据，落实可回滚的授权、表切换和故障清理。再核对 FastRPC 音频域挂接、模块加载、实际 I²S 时钟、双功放阻抗和温度限制、VI 反馈、失联时双路静音与复位。图命令、PCM 完成回执、HAL 发布与低音量听音仍未闭环，任何上游设备的出声记录均不能替代。

## 固定参考与许可

- [同机板级包 a92ee1d8](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/tree/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c/board/package) 的 Ace6tAdsp、Ace6tSpeakerProtection、QcomGlink 和 ShengGpr 标注 BSD-2-Clause-Patent。使用本机固定依赖，生成临时副本追加 GLINK 控制函数。保留上游原件。
- [K90 4aae580f 功放关断](https://github.com/iola1999/hackios-xnu-kernel/blob/4aae580f04c8a5e1f64b2a7086e73b7419b51e5e/xnu/files/bsd/dev/annibale/annibale_audio_amp.c#L972-L1027) 的仓库根许可证为 APSL 2.0，文件未见独立 SPDX。仅比较双路故障回退，未采用其阻抗、GPIO、寄存器或持久化策略。
- [Asteroids 1913e0d1](https://github.com/filipnavara/UniXNU-asteroids/blob/1913e0d160380435f443f5b37a0df9500eee35c6/package/AsteroidsAudioProbe.cpp) 与 [Xigua 4f4f083a](https://github.com/breezeczz/unixnu-xigua/blob/4f4f083a2cd264c439ff4043e82aeb847ab0107b/kernel/audio/XiguaAudioPcm.cpp) 所读文件均标注 BSD-2-Clause-Patent。仅用于核对时钟、图和流启停顺序，未移植板级参数。
