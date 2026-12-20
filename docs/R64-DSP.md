# R64 · P0 15 外放 · ADSP 控制与模块加载

**未实现/阻塞**。本版静音，出声把握 **0%**。No test needed this round。设备侧没有提供真实 VMID 和页表绑定，也没有功放双路保护与校准授权。新增业务实现能走同一 GLINK 和 GPR 编解码器，实际手机不能越过归属检查。未操作设备、执行分配、SCM 或 DMA，未启用功放。整包身份见[最终记录](R64-RESULTS.md)。

## 基线及缺口

最新主工作区实机是 R62 `f4aff8b5186474d0`，主树 pending、touch-staged 同号。独立重算 boot.img SHA-256 为 `412623a6f89556627c36a141e290ff3117afc5164e6d133ba6fd7cacabb4f010`。开发时 R64 隔离树 pending 为 R59 `9cd56ad020ba9e18`。根 README 的 R57 为历史快照。R63 仅有隔离候选。

本机 R62 终态快照的 22 项清单已重验。原件第 358–362 行表明 APM 两次请求中一次超时、一次回复，末次状态为 1。FastRPC 通道已上线。第 363 至 396 行六条缓冲统计均为 tx40=0。R62 没有发出申请，不能断言远端拒绝。R63 只申请缓冲。主机日本时间 10:41:47.761 至 11:20:57.009，末条可重组 FXUI 于 10:51:59.606 收到，设备回调时钟 1,000,888,464 µs，至末包主机单调时钟间隔 1,737.457 秒。USB 累计丢字节为溢出 0、争用 9,675、传输 0。OS 丢失总量未知。缺口不能排除异常，不累加同轮快照。

```sh
(cd "$HOME/Library/Application Support/Ace6T-iOS18/DeviceLogs/R62/f4aff8b5186474d0/terminal-20261220-112105-963771060" && shasum -a 256 -c SHA256SUMS)
```

## 改动与边界

- [plr_audio.py](../port-full74/device/scripts/plr_audio.py) 沿用单一 ADSP 工作线程。AMPE 关闭后增加双芯片状态读取。释放 WPSS 后核对 TFA 配置、两个 C.11 Hexagon 库的 ELF 头与 CRC、五份 ACDB 文件并准备命令。构建另验 SHA-256。读取的模块仅供音频域反向请求，禁止任意文件和持久化。
- [PlrAudioRuntime.hpp](../port-full74/device/package/PlrAudioRuntime.hpp) 接入同代 EFI 记录和 [授权检查](../port-full74/device/package/PlrAdspGrant.hpp)。本机 C.11 `device/live.dts` 第 10907 行 指定 VMID 22 和 37，音频 compute-cb 的 reg 为 4，标签移位 56。需确认全部 195 个数据页的实际翻译。固定上游 IOVA 和上下文编号没有采用。单次只读检查不能代替授权。未装入页面所有者时停在 NoOwner。
- [PlrAdspRpc.hpp](../port-full74/device/package/PlrAdspRpc.hpp) 实现音频域挂接、默认监听器注册、apps_std 的两文件只读流及 fd 映射和解除。保留待发帧，绝对超时。仅在完成应答后失效缓存和读取输出。先核对描述符、令牌及长度。v2 提前唤醒不会推进状态，尚未实现提前应答后的共享轮询字完成模式。无正常完成信号时超时关闭。
- [PlrAdspTransport.hpp](../port-full74/device/package/PlrAdspTransport.hpp) 将真实 GLINK 收发接至 AMDB 双模块注册、TX 与 RX 分别加载、核对非零句柄、解除临时引用，再分派给 [Playback](../port-full74/device/package/PlrPlayback.hpp)。业务包仅在同轮授权存在时发出。断链后撤销本实例回调，旧实例不能清理新所有者。未证实 DSP 静止时不得回收飞行中的页。PLR adspctl v1 的 state 依次为 Off、FileError、Prepared、NoOwner、Starting、Registering、Online、Lost。Online 只说明 AMDB 阶段完成，不能说明 VI 有效或播放成功。

## 离线验证

在 R64 隔离根目录执行。可选 --recipe 复用独立构建树中的 plr-touch/build.json，仅向临时目录写对象。

```sh
source env.sh
python3 -B tools/tests/r64/test-dsp.py
python3 -B tools/tests/r64/test-dsp-worker.py
python3 -B tools/tests/r64/test-play.py
```

ASan、UBSan 的合成双通道注入完成 17 次 FastRPC 发送、8 个反向请求、5 条 AMDB 命令。未提供 PCM 授权，图发送量为 0。覆盖满 FIFO、错误页授权、重复意图、过期应答、输出描述符被改、连续 12 个异常反向帧、撤销、旧回调、断链、DSP 报错及两个等待超时。首次回归检出库缓存指针中间值越界，调整偏移计算后重跑。第二组直接执行生成的工作线程，在无授权的双通道成功读入八个文件，只发 8 字节控制申请。旧 key、传感器模式、坏保护配置均发 0 字节。按 R63 编译参数独立生成 arm64e iOS 18.6 对象，15 条既有警告。所有回应和地址均为内存夹具，未运行 ELF。

## 固定源码及许可

[同板 FastRPC](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/blob/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c/board/package/Adsp/Ace6tAudioFastRpc.h) 与 [同板另一版本](https://github.com/zhangxucheng018/UniXNU-ace6t/blob/f40f949963b5e7e9f4622ce301a36cda573add6f/package/Adsp/Ace6tAudioFastRpc.h) 的 raw 头文件逐字节相同，SHA-256 为 `e0f182aa23286f3ca5d7c9fe5ea7e0595f00a0693ea7ec1b149ab3843d4fdbfe`。[模块注册与回复](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/blob/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c/board/package/Ace6tAdsp.cpp#L1274-L1319) 和上述头均为 BSD-2-Clause-Patent。复用了线格式与只读服务语义，改为非阻塞执行。

[OnePlus B16 原厂控制流程](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/qcom/opensource/dsp-kernel/dsp/fastrpc.c#L3098-L3259) 与 [回复标志](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/qcom/opensource/dsp-kernel/dsp/fastrpc_shared.h#L515-L522) 标注 GPL-2.0，仅对照语义。[AudioReach AMDB](https://github.com/AudioReach/audioreach-engine/blob/d416046c2acc858400adcc605b86954c63c34cae/fwk/api/modules/amdb_api.h) 为 BSD-3-Clause，仅核对命令结构。实际硬件以本机 C.11 为准。
