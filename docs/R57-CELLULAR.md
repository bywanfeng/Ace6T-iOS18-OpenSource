# PLR110 R57 蜂窝排查

**读卡、`*#06#`、外呼均未通过验收。** R56+ 的归档显示系统可以启动 CommCenter，但按打包的设备树和启动缓存，预期选择非蜂窝配置。缺少 PLR110 基带与系统之间的已验证传输路径。R57 的实包复核结果与此一致，尚无实机日志。

## 复现

在仓库根目录使用 Python 3.11 或更高版本和已有的本地 mtools。

```sh
python3 -B tools/check-plr-cellular.py f32ca18d2e079845
python3 -B tools/check-plr-cellular.py touch-staged
```

[离线脚本](../tools/check-plr-cellular.py) 只读 `work/full74/out/<nonce>`，先核对 boot.img 和 FAT 的 SHA-256，再直接取出内核、ADT、NGPUADD2 并核对各自哈希。解析实际 fileset、启动缓存和进程过滤配置。存在日志时还会核对提交记录、运行编号、镜像、内核、非模拟标记和 XNU 采集长度。输出仅含统计、行号和构建信息。退出码 0 表示读取成功。脚本始终保留三项硬件验收为 `unverified`。没有归档日志时 `archive_logs` 为空。

`touch-staged` 会随打包移动。最终复核使用 `6e1ef5e93d214c36`，详见 [R57 实包记录](R57-checks.json)。31 个 fileset 条目中没有匹配的基带条目，ADT 无 `baseband`，CommCenter 静态预测仍为 `noncellular`。Wi-Fi 的启动条件已匹配。日志列表已正确换行，包含 CommCenter、MobilePhone、WirelessRadioManagerd、callservicesd 和 wifid。本次已用 R56+ 实包和合成输入检查 DT 两种选择、HOST 误命中、敏感值不回显、畸形 ADT 和 NGPUADD2、非法归档编号。

## R56+ 实包和日志

- PLR110 / D74AP / 22G100，运行编号 `f32ca18d2e079845`，boot.img SHA-256 为 `790728ad9f456f6e976f453c34b0b6f792c8576f802a66740ef62ff2a44cf1fe`。
- `xpc/launchd.plist` 中 `com.apple.CommCenter.plist` 的 `_LimitLoadToDeviceTree` 要求 `baseband`，`com.apple.CommCenter-noncellular.plist` 的 `_LimitLoadFromDeviceTree` 排除该节点。打包 ADT 没有此节点。两份配置共用 Label、程序和 `com.apple.commcenter.oswatchdog`。只有前者提供 `com.apple.CellularPlanDaemon.xpc` 与 `com.apple.commcenter.carrierspace.xpc`。静态预测仍需对照运行时 DT 和服务注册，动态注册可能改变结果。
- 对照原始 `packages/d74ap/ipsw/22G100/kernelcache.decompressed` 的 243 个 fileset 条目，实包有 31 个。实包没有原版 AppleBasebandM20、AppleBasebandPCI、AppleBasebandPCIMAVControl、AppleBasebandPCIMAVPDP 或 IOPCIFamily 条目。实包仍有 AppleBaseband 字符串，单靠字符串会误判。未发现 QcomBaseband 或 coachz_modem 标记，NGPUADD2 的 fw 目录未见名字含 MPSS 或 modem 的文件。该检查无法排除静态链接、改名或其他固件来源。
- `work/full74/out/f32ca18d2e079845/xnu.log` 第 428 行仅建立 baseband_data 目录。第 606、618 行出现 watchdog 服务和进程。第 647、674、692 行心跳失败，第 731 至 3541 行共 156 次心跳成功。`live.log` 的 XNU 流第 1337 至 4145 行重复同批心跳。两者不得相加。未见 QMI、QRTR、UIM、SIM、MobilePhone 或 callservicesd 标记。HOST 层的 usbmodem 是日志串口名称。
- R56+ 插件中无 `etc/logdump/processes.txt`。检查后续包时，`literal_backslash_n` 应为 false 并核对 `logdump_configured`。早期暂存文件使用字面反斜杠和 n，`work/ios18/nuwa/package/fuxi-logdump.m` 用 fgets 逐行读，会截断并失配。过滤器选中进程仍不代表采集成功。保留状态和错误类别即可，勿收集号码、卡号或设备标识。

## 已有实现的边界

`work/radio74/ios.py` 指向旧 port-d74，其盘点只能用作原版参考。`work/radio74/services.json` 收录 CommCenter 所需的若干库，包括 libBasebandCommandDriversQMI、libTelephonyBasebandDynamic、libQMIParserDynamic 和独立的 BasebandVoice.driver。后续启用全目录音频 HAL 覆盖时需单独核验通话音频路由及此插件可见性。

`work/community-research/sources/qcom-baseband-dd0199c/README.md` 第 16、32、34 行描述 Coachz 的 SC7180 / iOS 17 数据路径和板级前提。`work/radio74/models.log` 是主机协议模型结果。`objects.log` 第 4 至 5 行显示单对象编译后仍需提供 coachz_modem_data_receiver、coachz_modem_data_send 等符号。PLR110 的 `device/live.dts` 第 10789、10820、38252 行分别为 alor-modem-pas、modem_qrtr 和 IPA 版本值 0x18。下一步应先验证本板 MPSS 状态、SMEM/SMP2P、GLINK/QRTR 服务发现和用户态通道。不要硬加 baseband 节点、复制 Coachz 地址或将 Wi-Fi 的 GLINK 日志作为基带证据。

## 单项验收

| 症状 | 需要同一运行编号上的证据 |
| --- | --- |
| SIM 不识别 | 基带服务可见，UIM 返回真实插槽及卡状态，CoreTelephony 和设置一致。另列网络注册状态，避免把无服务误判为无卡。 |
| `*#06#` 无反应 | 区分拨号器是否识别短码、系统查询有无响应、原生弹窗是否正确。设备本地核对，只记通过或失败。 |
| 无法外呼 | 分开验证语音注册、呼叫建立、接通、双向音频和挂断。需获准的测试号码和环境，数据联网不能代替通话验收。 |

本轮全部为离线读取，未接入手机、拨号、变更设备配置或写入任何分区。

## 板级复测与首个阻塞

**从硬件往上看，最早缺失的是接管 PLR110 的 MPSS 及其独立通信通道。** 本地构建的 Ace6tSmemBus 只打开 SOCCP 19、ADSP 2 和 WPSS 13。原厂设备树里的 MPSS 使用远端 1。现有 QRTR 能服务传感器，但运行在 ADSP 上。CommCenter 的配置门槛也存在，单独改变启动选择无法提供 MPSS、UIM 响应或语音能力。当前证据不能确定手机交给 XNU 时基带是否已被先前启动阶段拉起。

[复核工具](../tools/check-plr-mpss.py) 和 [C 主机测试](../tools/plr-mpss-host.c) 只读本地两份设备树、原厂 C11 OTA、社区代码和可选的现有构建记录。所有模拟数据只存在于主机进程内存。临时提取的固件镜像和测试对象仅在 `work/r57-scratch/cellular` 子目录存放，退出时清理。不访问设备、射频、用户分区或卡片，不发布系统服务。

```sh
work/venv/bin/python -B tools/check-plr-mpss.py --current-target
python3 -B tools/check-plr-mpss.py --skip-ota
```

首条命令会编译隔离的 C++ 对象和两组主机模型。去掉 `--current-target` 可在主包尚未构建时检查原厂资料和社区代码。第二条仅检查设备树与原版主机模型。主机测试通过只表示来源、边界和测试预期一致，`hardware_status` 始终保留为 `unverified`。

### 原厂板级路径

比对 `device/live.dtb` 和 `work/trees/selected.dtb`（DTB 4 加 DTBO 0），后者核对 `reports/boardcheck.json` 的 SHA-256。主固件区的 phandle 分别为 0x69d 和 0xa5，逐树解析引用后，所测资源一致。MDSS 的 `qcom,sde-kms` 属于显示，基带对应 `qcom,alor-modem-pas`。

| 项目 | 两份设备树一致的结果 |
| --- | --- |
| SMEM 与状态 | 共享区 0x81d00000，2 MiB，SMP2P 两个条目为 435、428。slave-kernel 的 fatal、handover、ready、stop-ack、shutdown-ack 依次对应位 0、2、1、3、7。 |
| 信箱 | IPCC 0x01106000，GLINK 的 client/signal 为 2/0，SMP2P 为 2/2。AP 与 MPSS 的 SMEM PID 为 0、1。不可由此推定 QRTR 节点号。 |
| 控制链路 | `glink-edge` 的标签为 mpss，基于 SMEM，通道 IPCRTR，接收缓冲为 2048×5、8192×3、17408×2。 |
| 存储与数据 | 原厂 rmtfs 共享区为动态 4 MiB，地址字段为零，不能当成物理地址。IPA 版本字段为 0x18，基址 0x03e00000，GSI 0x03e04000。C11 另含 `fw_ipa_gsi_5.5_p.elf`，与 Coachz 示例 IPA v4.2 不同。 |

### 真实固件与放置检查

实测本地 `PLR110_17.0.1.200_CN01_C11.zip`。核对 payload 元数据摘要、操作数据摘要和 modem 分区 SHA-256 `cbb6c6ee8c51302f2bfaa50da73df1af06722d4198a3a71006c79959b8cf68b9`。该分区为 FAT16，4096 字节扇区。使用 Nuwa 的 FatVolume 和分片读取器，逐项查找非空文件、核对长度并沿 FAT 链读取末字节。重建的三个元数据块与原厂 .mdt 逐字节相等。两个 MDT 实现均可对相同的分片视图做解析和段边界校验。

| 固件 | ELF 项数 / 实际分片 | Ace6t 字节跨度 | Nuwa 页对齐跨度 | 原厂保留区 |
| --- | --- | --- | --- | --- |
| modem | 28 / 27 | 226492416 | 226492416 | 0x8aa00000，216 MiB |
| modem_dtb | 3 / 3 | 84432 | 86016 | 0x99500000，512 KiB |
| ipa_fws | 5 / 5 | 34152 | 36864 | 0x99590000，40 KiB |

modem 的第 26 号段文件大小为零，内存长度为 4096 字节，恰好到保留区末端。缺少 `.b26` 符合原厂布局。段放置测试覆盖缩短一字节时必须拒绝。原厂 OTA 内存在这些固件，不等于启动包已携带或基带已运行。测试没有执行加载或认证操作。

### 社区代码与当前构建

最终重跑时 `native.json` 的原生内核 SHA-256 为 `b75efeccbd1dea925a382439fc880b3801e49d4f96afc83c4bd8fcd284eda15a`，PlrTouch 归档为 `7ac5c01ffa250e78e7a9098b2c9f8bd2f259b908e94183c0e3d3bcd39f365493`。打包后内核集合另有摘要。当前板级总线的命名连接仅指向 SOCCP、ADSP、WPSS，未发现 MPSS 远端 1 的连接。

- pinned Ace6t `a92ee1d` 的 QcomSmp2p 可在主机识别远端 1 的状态变化并拒绝错误 PID。QcomGlink 在两个本地 FIFO 上完成协商。按 Ace6tSmemBus 新分配 16384 字节 FIFO 测试，单次发送 8176 字节可通过，8177 字节返回 TooBig。原厂接收缓冲尺寸和单次发送上限不能混用。
- Nuwa `3a90d55` 的原版 QRTR 仅有 32 个远端槽。测试先公布 32 个无关服务，再公布 UIM，原版忽略第 33 项。Coachz 的 QMUX 表有 64 项，能保留本例。R57 暂存的运动版 QRTR 已扩至 128 项，同一用例可以保留 UIM，但单次净载荷从 480 缩至 224 字节。这是适配限制，未在手机观测到服务溢出。用例还覆盖删除、重连、截断 QMI 帧和仅含失败结果的 UIM 状态帧，未构造卡数据。
- `qcom-baseband-dd0199c` 的 coachz_baseband.cpp 用实际 R57 arm64e 编译记录隔离编译通过。271 个外部符号里 `___ubsan_handle_add_overflow_minimal` 仅在本地符号表可见，`_coachz_modem_data_receiver`、`_coachz_modem_data_send` 在本机内核全符号表也不存在。该实现仍需板级数据回调及符合 22G100 的接口验证。Annibale 的 NAS 和 rmtfs 片段也依赖其专用服务和板级状态。

有意义的下一项实机证据是独立的 MPSS 启动状态、SMP2P ready 与 fatal、正确远端 IPCRTR 的服务增删和 UIM 请求结果类别。之后才能分别验证 CommCenter 角色、读卡、短码及语音。采集应排除卡数据与标识符。
