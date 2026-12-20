# R65 原厂 Wi‑Fi、内置麦克风和震动对照

| 编号 | 状态 | 结论 |
|---|---|---|
| P0 07 Wi‑Fi | 已改待实机 | 定向扫描和接收边界已进入 R65 隔离编译。外网、开关重连和真实列表仍未验证。 |
| P2 08 麦克风 | 未实现/阻塞 | C.11 音频库给出了有条件的 ODM 优先顺序。缺采集 DMA、HAL ReadInput、AID0 输入图和实机录音回放。 |
| P2 14 震动 | 未实现/阻塞 | 809 波形、默认模式和设备树已核。未接通 I²C 驱动、功率和停止保护。 |

全程仅用本地已有数据、固定版 OnePlusOSS 参考资料和主协调提供的同机只读快照。未运行设备命令，未修改官方固件、校准或上游树。新工具均离线运行。08、14 本轮无需用户复测。

## 07 已改待实机

R65 隔离归档 160eee43b59a87e4 的 plr_wifi.py 摘要为 2f20ebe58433be8e94765a09e1c1499a493f23e14b58e08c87ca0c658ec37063。Ace6tWifiNet.cpp 和 Ace6tWifiProbe.cpp 在单独重建、整包构建目录和 build.json 的 SHA-256 一致，分别为 50c8c6c11c52d83f14a371ced4ef27516c3325bb55e55c1aca374c3cc278697b 和 06ff47d0d2d0468891bb74d93ff4fb3b251b35832765583cd941f8c7c7960b47。独立 arm64e 对象编译输出 14 和 36 个警告，含既有类型转换。重新用整包构建的生成正文跑 ASan、UBSan 和 R64 对照，结果如下。

| 合成输入，使用生成后的真实函数 | R64 | R65 |
|---|---:|---:|
| 两处 SSID 读取失败及过长字段错误扩大为全表 | 3 | 0 |
| 定向成功但未找到目标后，仍枚举同频道旧目标 | 1 | 0 |
| 已连接，4 次间隔 1 秒相同定向请求额外生成频道条目 | 104 | 0 |
| 误交付原始包、丢弃标志、802.11 片段或多缓冲散片 | 7 | 0 |
| 正常帧交付 / DMA 缓冲归还 | 7 / 14 | 7 / 14 |

同名复用仅限同代次、同连接起点、同频道掩码且最近 5 秒有真实命中的请求，观察时间取原始 seenAt，缓存查询不会续期。首次请求、范围变化、失败、清空、重连和过期路径均另测。保留 R64 获取地址后保护窗口逻辑。104 是夹具的频道序列长度，不能用它估计实机延迟。

依据 [WCN7750 v1 REO](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/qcom/opensource/wlan/fw-api/hw/wcn7750/v1/reo_destination_ring.h#L85-L163) 和 [Linux 分散接收](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/qcom/opensource/wlan/qca-wifi-host-cmn/dp/wifi3.0/be/dp_be_rx.c#L946-L972)，将单包聚合的 first/last 位与跨缓冲 continuation 位分开。当前固件配置 1664 B 可容纳 120 B 元数据、最多 3 B 对齐和 1514 B 以太帧。没有实现分散包重组。硬件标记为跨缓冲的包不拆开误投，按环保留到尾片，异常输入整批验证成功才提交状态。PLR wlanlayout 记录累计排除数、各类标志、链数、片段数、短链及当前未结束掩码。分项可重叠，不能相加。新 HtcProbe 建环时清零，openReo 在同一环跨连接时保留未结束链，避免旧尾片误投。若硬件重置而软件没有重建环且旧尾消失，下一完整帧可能被识别为尾片，须看该行和真实丢帧。现有解密和来源校验保持原样。

Android 驱动绑定 icnss2 / WCN7750，MTU 为 1500。live.dtb 逐项匹配 wcn7750 子树 65 项、aw_haptic 21 项，合计包括 8 个 Linux 合成的 name 属性。整份 FDT 摘要有差异，不能推及其余节点。16 个 Wi‑Fi 输入文件与同机摘要相符，bdwlan.elf 与 regdb.bin 取 ODM 版本，firmware_mnt 同名 regdb 不同。WPSS 10 个文件段负载 8255116 B，第 11 段只填零，运行跨度 0x1900000。未更换固件。Android 活跃扫描参数不能直接套给当前被动扫描。

## 08 仅诊断

三份 C.11 二进制摘要锁定在 [pal-route.rs](../tools/tests/r65/pal-route.rs)。以下是文件内偏移，本机这些 ELF 的对应节虚拟地址与文件偏移相同。只检查正常文件选择与 ALSA 绑定。

1. 同机 audio-ctl 的 ro.boot.product.vendor.sku 是 alor，硬件 SKU 为 7。libar-pal.so 的 ResourceManager::init_audio 在 0x1b2494 调 getFileNameExtn，0x1af9c0 起按短横分词，遇 snd 前缀停止。alor-mtp-wcd9378-snd-card 对应完整后缀 alor_mtp_wcd9378 和去掉末项的 alor_mtp。0x1b24c0 读 vendor.sku，0x1b25fc–0x1b2758 生成 /vendor/etc/audio/sku_alor/ 下 mixer_paths 和 resourcemanager 两组带后缀的 XML。实际完整 SKU 文件存在。
2. 同库 0x22dc24 取 libopluspal.so，0x22dcc4 为 dlopen，0x22df3c 为 dlsym。0x1b2428 的 GOT 项 0x236278 对应 OplusPalExt::mPalIntf。非空时 0x1b2778 和 0x1b27f4 通过虚表 +0x98 分别调整两份完整路径。libopluspal.so 的 OplusPalIntf 虚表 0x16c3a8 加 0x10 再加 0x98 正好是 0x16c450，重定位到 0xf2ae4 的 updateFilePath。0x166654 转入 0xfdbb8，基名加 .xml 后由 0xfdc14 调 parseConfigFile。
3. 0x5d65c–0x5d678 立即数按小端拼为首目录 /odm/etc。0x23d42 是第二目录 /vendor/etc/audio/oplus。目录向量在 0x170f58，0xfd53c 取首尾，0xfd98c 每次前进 24 字节。0xfd47c 以 r 打开 /proc/audio_config/path，若非空先在各目录内尝试相应子目录。audio-sku 现场确认该节点不存在，按 0xfd5cc 直接尝试根目录。0xfd97c 调 access(F_OK)，0xfda18 将命中路径写回，0xfdc38 替换初始名。该快照只有 /odm/etc/mixer_paths.xml 和 /odm/etc/resourcemanager.xml 两个无后缀默认文件命中，摘要与首份快照完全相同。
4. libar-pal.so 的 0x1b2858 调 audio_route_init。libaudioroute.so 的 0x49c0–0x49e0 选非空入参，随后 fopen。第一次返回空才走 0x1b28e8 去变体重试。ResourceManager 构造函数在 0x1b01a0 调 XmlParser，0x1b01c0 测试返回值 -2，符合才经 0x1b0244 重试去变体名。去变体文件是否存在未核。

**据此，扩展已正确加载且 PAL 可访问文件时，优先采用 ODM 配置。** 若扩展缺席或无权访问，可能保留 SKU 路径。文件存在不足以证明 PAL 进程已成功打开或录音应用确实选择了该设备。现场未采到实际的开流路径。

ODM 的 handset-mic 是 CODEC_DMA-LPAIF_RXTX-TX-3，Android PCM36 capture，48 kHz、24 位、双声道。SKU 同名配置为 DMIC3 单声道。WCD9378 VA SoundWire 的 TX、RX 设备号及引用均吻合。依据 [ADC 通道定义](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/qcom/opensource/audio-kernel/include/bindings/audio-codec-port-types.h#L68-L96)、[WCD9378 的运行时映射](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/qcom/opensource/audio-kernel/asoc/codecs/wcd9378/wcd9378.c#L602-L620) 和 [主控索引换算](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/qcom/opensource/audio-kernel/soc/swr-mstr-ctrl.c#L925-L948)，ODM 混音器覆盖了 ADC3 的静态目标。ADC_HIFI 对应 [9.6 MHz 通道时钟](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/qcom/opensource/audio-kernel/asoc/codecs/wcd9378/wcd9378.c#L955-L969)。

| 输入 | 从端索引 | DT 默认类型 → ODM 控件 | VA 主端口 / 内部索引 | 通道掩码 |
|---|---|---|---|---|
| AMIC1 → ADC1 | 0 | 46 → SWRM_TX1_CH1 (46) | 2 / 1 | 1 |
| AMIC4 → ADC3 | 2 | 48 → SWRM_TX3_CH1 (54) | 4 / 3 | 1 |

另有 SMIC MUX0=SWR_MIC8 到 DEC0 以及 SMIC MUX1=SWR_MIC0 到 DEC1。未用这两个名称臆推最终 PCM 物理声道顺序。

## 14 仅诊断

快照确认项目 24855，I²C 16 上 0x5a 绑定 aw_haptic。device_id_show 从结构体取 809，不能由该值或固件前缀确认硅型号。固定版 [波形选择](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/oplus/kernel/vibrator/oplus_haptic/aw_haptic/haptic_hv.c#L636-L741) 与 [波形表](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/oplus/kernel/vibrator/oplus_haptic/haptic_common/haptic_wave.h#L44-L59) 显示默认 CRISP 选 aw8697_haptic_170.bin，4395 B、14 槽，SOFT 选 aw8697_haptic_170_soft.bin，4653 B、9 槽。两份 C.11 文件和本机摘要各自吻合。工具校验加和、表头、连续地址、边界和 34 个损坏输入。

[初始化](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/oplus/kernel/vibrator/oplus_haptic/aw_haptic/haptic_hv.c#L2607-L2608) 给 CONT，普通[振动工作线程](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/oplus/kernel/vibrator/oplus_haptic/aw_haptic/haptic_hv.c#L1096-L1136) 覆盖为 RAM_LOOP。对应 oplus_bsp_haptic.ko 的 aw_activate_mode_show 在 0xfb0c 读对象 +0xf，vibrator_work_routine 的 0x10ca8 将 work -0x439 清零，work 在对象 +0x448，字段相同。未读取用户校准、未通电驱动。下一步依赖真实芯片、功率保护、时限关断和硬件就绪证据。

## 离线复查

从主目录运行。D、P、T、Y 分别指向本机只读的 stock、audio-route、audio-ctl、audio-sku 目录，路径由本机交接记录提供。

~~~sh
source env.sh
export PATH="$HOME/.cargo/bin:$PATH"
ROOT="$PLR_PROJECT_ROOT/work/r65-scratch/isolated"
OLD="$PLR_PROJECT_ROOT/work/r64-scratch/isolated"
SRC="$ROOT/tools/tests/r65"
set -eu
: "${D:?}" "${P:?}" "${T:?}" "${Y:?}"
for x in "$D" "$P" "$T" "$Y"; do (cd "$x" && shasum -a 256 -c SHA256SUMS); done
OUT=$(mktemp -d "$PLR_PROJECT_ROOT/work/r65-scratch/verify.XXXXXX")
export TMPDIR="$OUT"
for f in wifi stock-peripherals pal-route; do rustc --edition=2021 -D warnings "$SRC/$f.rs" -o "$OUT/$f"; done
K="port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree/build/plr-touch/plr-peripherals"
"$OUT/wifi" "$ROOT" "$OUT/ab" "$ROOT/$K" "$OLD/$K"
"$OUT/stock-peripherals" "$ROOT" "$D" "$PLR_PROJECT_ROOT/work/r57-scratch/radio/odm-unpacked"
"$OUT/pal-route" "$D" "$P" "$T" "$Y"
~~~

主目录最后 iOS 实机、pending 与 touch-staged 是 R62 f4aff8b5186474d0，SHA-256 412623a6f89556627c36a141e290ff3117afc5164e6d133ba6fd7cacabb4f010。R64 和 R65 隔离目录 pending 均是 9cd56ad020ba9e18。R64 touch-staged 为 5b4bb2b509bdb505，SHA-256 af4e6cd86afa75d3622d69e85432439f1bc2f2c80a62fe5eb4b8cba777e76431。R65 touch-staged 为 160eee43b59a87e4，SHA-256 174df8cd1cb20b9d8732dbb3b912978352ba3a3018e843f2acefe737636be016。三份镜像均只读重算。

R62 终态目录 ~/Library/Application Support/Ace6T-iOS18/DeviceLogs/R62/f4aff8b5186474d0/terminal-20261220-112105-963771060/，目录内校验 shasum -a 256 -c SHA256SUMS。按交接 USB 累计 overflow/contention/transport 为 0/9675/0 B，OS 丢失未知，末次完整 FXUI 日本时间 10:51:59.606，设备回调单调时间 1000888464 µs，至末包主机单调缺口 1737.457 秒。取址后用户反馈仍无法上网，尚缺同窗网关、路由、DNS、外网双向收发与重连证据。未把 R62 结果外推到候选镜像。
