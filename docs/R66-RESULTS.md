# R66 两个 P0 的结果与验收条件

2026-12-20 · PLR110 / SM8845 · D74AP 22G100 · 隔离工作区

**07 Wi-Fi 已改待实机。15 设备无声音仍为未实现/阻塞。** 上一份用户实测仍是 R62。没有对本轮发出引导、开声或重复测试请求。没有连接设备、改变 ColorOS、分区或槽位。没有导入个人校准值，没有改动设备的任何持久化资料。

## 1. 本轮改动与把握

| 机主问题 | 改动 | 状态 | 单轮把握与依据 |
|---|---|---|---|
| 07 列表反复刷新 | 当前连接内复用同一频道近期结果，代次改变时抛弃过期完成。完整列表和定向扫描仍有各自的过期条件 | 已改待实机 | 中。真实生成函数可复现短时间内反复发起的额外扫描。不能解释系统主动重画列表的全部情况 |
| 07 取址后无法上网 | 连接及扫描时处理延迟到达的映射，分离发送描述符与缓冲，等待接收完成，重选网络服务，修复部分 DHCP 配置的恢复 | 已改待实机 | 低。队列和配置层都有旧版失败对照，R62 缺少取址后用户态原始记录，不能确定手机实际停在哪一步 |
| 15 本机扬声器 | 双路 DMA 后端、故障处理、双功放、暂停后恢复、跨传感器的工作线程寿命和损伤锁存均已修改 | 未实现/阻塞 | 0%。缺内存及中断独占证明，未安装能提供实时双路保护的监督者，镜像保持静音。本轮无需试听 |
| 本地控制台 | USB 支持较长的内核行，溢出有明确标记。没有新增正文筛选 | 仅诊断 | 不列为功能修复。不能恢复历史丢失，也没有证明 R62 用户态回调停止的原因 |

## 2. 旧版失败与新证据

全部为主机上执行实际源码、生成函数、模拟硬件及离线核对。模拟接入点、内存授权、寄存器和时钟只存在于测试进程。

### 07 网络

详见 [网络回归、原厂和社区对照](R66-NET.md)。与 R65 比较，四次短间隔单频道请求的额外固件扫描从 4 次降为 0 次，第 5 秒重新扫描。连接后的 31 条控制环指示由 0 条归还变为全部归还，较晚的映射生效。接收完成位迟到时，原来丢掉的第一包现在送到网络接口，后面尚未完成的缓冲不会提前归还。切换同一接口上的服务后，读取过时服务从 43 次降到 0 次。普通网络不触发额外刷新，明确的手动设置、VPN 和路由策略保持原样。

另以 7 个 mbuf 的限制跑 6,350 帧、900 次重试，逐字节一致，结束时未释放计数为零。已保留一条**未解决**的人工反例，重复注入一条已经回收、且槽位已复用的旧回执会误清新发送状态。没有真实重复投递证据。未擅自占用固件的 cookie 位。R62 还有 20 条 WebKit 启动拒绝，未将网页子进程故障直接等同于 IP 故障。

### 15 音频

- [设备内存后端](../port-full74/device/package/PlrAdspDmaXnu.cpp)按本机 EFI 保留记录、XNU 排除区、页地址、实际拥有者和中断核验顺序接入。[故障处理](../port-full74/device/package/PlrAdspPermitXnu.cpp)在中断登记前核对同一份启动回执。覆盖 195 页 FastRPC、3 页 PCM、208 个物理页拒绝、两种 EXIDS、作用域内 112 个上下文中断和部分注册失败。当前包没有发起主动授权的调用方。可信的独占权不能从“页未被 XNU 使用”推导出来。[原厂 Gunyah 逻辑](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8845/blob/2774f857d6e77443de95defbf1199e0afdc14d9a/drivers/virt/gunyah/gh_rm_iface.c#L3027-L3087)也不提供任意物理页的当前完整所有者清单。
- [音频传输](../port-full74/device/package/PlrAdspTransport.hpp)在通道先准备好、合法内存授权稍后才到时重新验证并继续。旧版保持发送 0 次，新版同一夹具开始第 1 次 RPC。通道变化或已断链时仍拒绝。真实手机没有这样的授权回执。
- [双功放驱动](../port-full74/device/package/PlrTfaPair.hpp)依据 C.11 的 oplus_audio_tfa98xx_v6 模块和本机导出的 608 字节配置。仅匹配的芯片才使用对应 18 项易失初始化，未借用另一型号的寄存器 0x76 冷启动值。两侧原始配置的欠压保护旁路都会触发本项目的安全拒绝。只改内存中的工作副本，保持欠压、过流保护并回读，未修改原件。字段见 [一加 TFA986x 定义](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/oplus/kernel/audio/codecs/tfa98xx-v6/tfa986x_tfafieldnames.h#L221-L228)。[同机音频实现](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/blob/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c/board/package/Ace6tAdsp.cpp#L518-L643)及 [K90 功放驱动](https://github.com/iola1999/hackios-xnu-kernel/blob/4aae580f04c8a5e1f64b2a7086e73b7419b51e5e/xnu/files/bsd/dev/annibale/annibale_audio_amp.c)仅作顺序对照。
- [播放控制](../port-full74/device/package/PlrPlayback.hpp)区分冷启动与连续保护检查，维持 10 ms 检查期限。12 次读操作中程序请求的固定等待从 10,656 µs 降至 5,904 µs，未测硬件拉伸、MMIO 和调度耗时。HAL 停供后双侧静音待机，新生产者和队列重新验证后允许恢复。关断时先通知两侧再确认，左侧卡住不会再让右侧额外等待 50 ms。主机覆盖 21 条图命令、两轮各 3 个音频周期、357 处总线故障注入。没有送真实音频。
- 运动初始无样本 10 秒、运行后停报 5 秒曾直接终止共用线程。现仅有合法活跃音频可以独立维持它，启动有界等待，失去授权、通道断开或关闭仍会停止。旧版和新版各 30 个用例，另外以真实 GLINK/QRTR 的内存通道验证恢复和幂等停机。未打开运动服务时的启动路径和已在运行的 ADSP 接管仍受独立限制。
- [原厂模块核对](../tools/tests/r66/vi.rs)直接比较镜像中的两个 DSP 动态库与 Android 快照，校验两图上 0x4032 到 0x40cc 的控制连接和 0x08001231 意图。内部 IMCL 传递可复用地址，不能当成样本序号。0x00808d 回复的两个大端 24 位字分别为变化与当前损伤。旧保护逻辑只查变化。对两个低字节的 65,536 种组合，漏检从 12,288 组降至 0 组，已有故障保持锁存。**此计数不能推算实际损伤或发生率。** [跟踪项核对](../tools/tests/r66/mtrk.rs)显示芯片温度可沿用旧值，算法检查可被跳过，单位增益可在保护关闭时返回。返回长度正常和两个字均为零也不能单独放行。

## 3. 仍然缺什么

07 还需要同一个 BOOT_ID 与同一连接下的真实网关应答、默认路由、DNS、外部收发、列表稳定性和重连。必须分清网络传输失败与应用启动失败。15 还缺有效期覆盖整个会话的物理页范围授权、TZ 参数页共享、跨驱动 SMMU 配置锁、故障中断及 PCM 停滞事务终止顺序、双路校准与芯片匹配、两侧采样时间与序号、热保护与独立关断。已找到原厂资料，未证实这些条件在 XNU 上成立。未接通授权和保护的版本禁止作为试听候选。

08 录音、14 震动、基带、蓝牙、相机、手电筒和其他问题保持原排期，未增加通过结论。GPU、键盘与设置图标继续沿用上轮状态。本轮不安排这些项目复测。

## 4. 打包证据

| 位置 | BOOT_ID | boot.img SHA-256 |
|---|---|---|
| 主目录最近一次实机、pending 和 touch-staged | `f4aff8b5186474d0` | `412623a6f89556627c36a141e290ff3117afc5164e6d133ba6fd7cacabb4f010` |
| 隔离 pending 仍为 R59 | `9cd56ad020ba9e18` | `b50970f7bc14c9c42a2fb094fe6e79ce3a86a12d238b05c6acea36417a7e7cfa` |
| R65 对照 | `160eee43b59a87e4` | `174df8cd1cb20b9d8732dbb3b912978352ba3a3018e843f2acefe737636be016` |
| R66 中间版，保留但不用于验收 | `ca3ee839d8179bd7` | `4fb14ce4567b656588cbfe1ece54e946ff20ff37cd56c742d8712347b4e12e89` |
| R66 隔离 touch-staged | `d3140c1b1a09ba0b` | `461d8315666a80b7cae47a20388ccb36f8ecef613991f16c23faf1f13dd2446c` |

[实包清单](R66-checks.json)对应 184,717,312 字节的最终镜像。内核未解析符号 0，附加包 40,127,280 / 43,007,120 字节，116 项，8 个 CDHash。反提校验 DarwinBoot、启动参数、信任记录和本地原文采集器。分别核对 112 个源码和工具摘要、19 个生成文件和 11 个对象与静态库成员。主机回放 38 个分段、8,262 块、8,659,980,407 字节。没有提交或设备回执。继承的 R60–R64 检查脚本使用原门禁名称。旧 R62 测试依赖已删除的发送函数名称，现逐条验证真实的握手包发送、重试、旧完成及 32 个槽位。旧 R63 补丁次序检查已更新为完整的三项尾序，GPU 附加包补丁保持最后。更新后全部重跑。

USB 已连接的开发内核中，测试用 380 字节正文加换行由 255 字节恢复至 381 字节，UART 保持原值。88 组边界和 6,000 条并发记录通过。16 个 4 KiB 缓冲槽不足或 USB 未连接时仍有短路径限制。传输拥塞可丢字节。没有改动用户态原文策略，未解决 R62 用户态心跳停止。

## 5. 复核与机主动作

**本轮无需机主操作。** 主机重新检查只在已经构建的隔离目录运行，需保留 R65 对照和本机依赖。新工具以 Rust 编写，XNU、原有生成器和使用真实驱动的夹具沿用项目原接口。

~~~sh
source env.sh
source "$HOME/.cargo/env"
export PLR_PROJECT_ROOT="$PWD" PLR_STAGE_ONLY=1 PLR_TOUCH_IMAGE=1 PLR_MPSS_CLIENT=1
stock="$HOME/Library/Application Support/Ace6T-iOS18/DeviceLogs/Android/PLR110-stock-20261220-131221-Ep6rdlnK"
d=$(mktemp -d)
export CARGO_TARGET_DIR="$d/target"
v=tools/tests/r66/verify/Cargo.toml
cargo run --offline --locked --release --manifest-path "$v" --bin sources
cargo run --offline --locked --release --manifest-path "$v" --bin plr-postflight | cmp - docs/R66-checks.json
rustc --edition 2024 -D warnings tools/tests/r66/run.rs -o "$d/run"
"$d/run" "$stock" "$d/tests" ../../r65-scratch/isolated
PLR_MPSS_CLIENT=0 work/venv/bin/python -B port-full74/device/scripts/plr_motion.py --self-test
bash tools/tests/r64/run.sh --local
~~~

源码包可在还原后独立执行上面的 sources 核对，完整镜像核对需本地构建归档、冻结清单和对应的工作区指针。原始数据仅留本机。R62 使用 `~/Library/Application Support/Ace6T-iOS18/DeviceLogs/R62/f4aff8b5186474d0/terminal-20261220-112105-963771060/`。进入该目录和上面的 stock 目录分别执行 `shasum -a 256 -c SHA256SUMS`，22 项和 61 项全部一致。Android 文件为静态快照，无连续播放现场。R62 USB 累计溢出、争用、传输损失 0 / 9,675 / 0 字节，OS 丢失未知。末条完整 FXUI 主机日本时间 10:51:59.606，设备回调单调时间 1,000,888,464 µs，距末包主机单调间隔 1,737.457 秒，覆盖取址时段。不叠加同一轮的早期检查点。
