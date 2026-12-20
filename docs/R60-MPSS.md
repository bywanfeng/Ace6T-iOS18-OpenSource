# R60 基带观测、C11 固件与接管条件

**R59 的十次早期采样没有看到基带入站项。R60 延长观测，并完成 C11 固件的主机内存试装。当前仍没有基带认证、卡状态、驻网或拨号通过证据。** 本页区分历史实机观察、R60 可编译的被动路径、隔离测试和仍缺条件的硬件路径。没有改动 ColorOS、槽位、实体 NV 或用户数据。

## 这次实机日志能说明什么

[旧清单](R59-checks.json)记录签发前的 R59 包。其后同一编号 `9cd56ad020ba9e18` 有独立的实机归档。两个时间点应分别核验。[历史校验脚本](../tools/tests/r59/test-evidence.py)用归档自己的 `source/device/package` 复核 12 个头、2 个实现和原清单固定摘要。当前开发目录的同名文件不参与历史校验。

| R59 原始 xnu.log | 命中及边界 |
| --- | --- |
| MPSS 第 191 至 626 行 | 10 次均为 result 6、items 12、state 0、restart 0。radio 同期 10 次 auth 和 ready 均为 0，端口错误 50 |
| CommCenter 第 705 行 | 首次 exec。主机记录首个基带样本至最后一个样本相隔 54.120 秒，最后样本比首条 CommCenter 记录早 21.086 秒 |
| 看门狗 | 5 次早期 checkin 错误，随后 228 次成功。只说明进程响应。该记录不能选择蜂窝角色 |
| 进程标签 | 348 条 CommCenter、44 条 callservicesd、8 条 WirelessRadioManagerd 的 FXLOG。没有将提及进程的正文计成该进程发出的事件 |

[读表实现](../port-full74/device/package/PlrMpssSnapshot.hpp)输出十进制位图。12 等于 4 加 8，只见 478 描述符和 479 AP 发送区。其余三位为 1 对应 AP 出站 428、2 对应入站 435、16 对应接收区 480。6 是 NoInbound。无入站时 state 和 restart 的零值不能解释为真实远端状态。若另有未遍历的缓存列表且未见入站，结果为 10。SMEM 分区存在、静态 ready 位、重启握手位都不能单独证明远端活性。

[对照测试](../tools/tests/r60/test-fifo.py)在隔离 AArch64 模拟器里仅执行 C11 原版 smem.ko 的只读私有项查询。在 256 个构造布局上对照 1,280 个项目查询，另验缓存分区保守返回。它验证查找规则，不包含实机 SMEM 快照，仍不能推断 R59 第十个样本之后发生了什么。

## R60 可编译的观测路径

[PMIC 工作线程](../port-full74/device/scripts/plr_peripherals.py)沿用现有 SMEM 映射。[时间表](../port-full74/device/package/PlrMpssSchedule.hpp)按线程首次观测的单调时钟计时。旧的前 10 次仍为 MPSS v1、radio v2。后续使用 MPSS v2、radio v3，附加 elapsed_s 和 changed。约在 90、120、180 秒，5、15、30、60、90 分钟，2、4、6、8 小时观测，此后每 4 小时一次，最长 7 天。固定最多 62 组，加上最多 37 组变化记录。没有强行补写错过的样本。前几次延迟观测针对 R59 的启动时序，没有订阅 CommCenter 启动事件。

[工作线程回归](../tools/tests/r60/test-mpss.py)在主机上用真实生成线程代码与模拟时钟执行 7 天，14,311,404 次轮询、201,544 次模拟 PMIC 发送，记录 62 个固定点和 1 次构造变化。只有显式停止才离开线程。该测试不代表手机已连续运行 7 天。

[收发指针检查](../port-full74/device/package/PlrMpssPong.hpp)在解引用前校验两对头尾和两个数据区，拒绝空指针、溢出、别名、错误对齐、无效长度、错误阶段和过期代次。额外的 51 个非法和 129 个合法布局测试均符合预期。这些检查无法证明任意非空地址已正确映射。未来独立所有者还须证明每个地址的区间与权限。

第二轮复核发现，打印间隔从第 54 秒跨到第 90 秒时，先前的采样策略会使持续就绪的测试端在第 66 秒失效。[Runtime](../port-full74/device/package/PlrModemRuntime.hpp) 保留 12 秒时效。现在同一个串行工作线程在收到同代两项成功的认证回执后，按 1 秒目标间隔单独更新观察，打印预算耗尽后仍可更新。新代次触发立即观察。缺失超过时效、时钟回退、异常、重启位变化、就绪消失等仍会失效。主机夹具在生成后的 PMIC 循环中验证了晚到回执、第 66 秒与第 90 秒、停止打印和工作线程停滞。实包未启动活跃服务，未产生认证回执时保持被动频率。未来接线必须把回执和状态更新交给同一个串行所有者，不能让两个线程并发写入 Runtime。没有应用层往返，无法确认基带通信。禁止从无回应直接切换到冷启动。

控制请求、服务重绑和热插拔分别见 [Owner 回归](R60-OWNER.md)。共享窗口、发送阻塞与消费确认见 [RMTFS 回归](R60-RMTFS.md)。

### 同一次采样中的 ADSP 和 WPSS 对照

R59 第 325 行中，Wi-Fi 子系统 WPSS 启动前读到描述符、发送区和接收区长度分别为 32、16,384、0。第 326 行开始 WPSS 启动，第 334 行网络接口启动返回 0，第 342 行扫描得到 48 项。第 331 和 351 行的 MPSS 位图仍为 12。这说明同一套 SMEM 机制能够随另一个处理器启动而变化。它既不能证明基带已起，也不足以证明 Wi-Fi 已关联、获得地址或联网。

[新增对照](../port-full74/device/package/PlrSmemPeers.hpp)只在调度器已决定输出样本后执行。沿用 PMIC 的 2 MiB 映射，不开新计时器，不访问数据区、缓存列表或 FIFO 内容，不申请条目、不应答重启。单条日志格式为 `PLR peers v1 sample=%u ref=%u adsp=%u aitems=%u wpss=%u witems=%u`。按同一镜像的 sample 与 radio、MPSS 两行对应。对照不参与认证、ready 或连接状态判定。

| 处理器 | SMEM 远端 | AP 发出，位 1 | AP 接收，位 2 | 描述符、发区、收区，位 4、8、16 |
| --- | ---: | ---: | ---: | --- |
| MPSS | 1 | 428 | 435 | 478、479、480 |
| ADSP | 2 | 429 | 443 | 478、479、480 |
| WPSS | 13 | 616 | 617 | 478、479、480 |

ref 为 0 表示两遍额外读取的 MPSS 元数据稳定，位图与原样本相符。adsp 和 wpss 为 0 才解释相应的 aitems 和 witems。1 至 7 依次表示窗口、表、缺分区、分区、列表、缓存未查、两遍变化。ref 另有 8 表示与原观测不符或不可对照。非零状态下控制项位图置零，不能据此判断项目不存在。两次读取相符只限比较过的元数据，不能证明未发生重启或远端持续运行。

- 若 ref、adsp、wpss 均为 0 且 WPSS 的收区或入站位随该处理器启动出现，MPSS 仍为 12，则优先调查 MPSS 自身启动与交接。
- 若两侧均出现结构错误、表变化或原观测不一致，先检查映射、缓存属性及取样时序。仅有描述符和发送区不能推导远端固件成功或失败。
- C11 smp2p.ko 在 0x3f0 读取 qcom,smem，0xa84 用第二项分配 AP 出站，0x760、0xd64 用第一项查询入站。0xb28 至 0xb34 可沿用大于 1 的入站版本。当前 MPSS 观测器只接受版本 1。若遇到其他版本且 435 存在，它会报告 BadInbound 7，与 R59 的 NoInbound 6 能区分。

[测试](../tools/tests/r60/test-peers.py)用原厂 smem.ko 的分区选择、分派和私有表查询代码，读取模拟器中的只读构造表。基础的 64 种布局连同 C11 原厂参数构造的 32 种布局，共 96 组、1,440 个私有查询和 96 个同号全局对照均通过。已有 AP 与 MPSS 私有分区时，缺失 435 不会回退读取全局同号项。[访问检查](../tools/tests/r60/test-peers.cpp)覆盖 1,024 组对照位图、两个表项方向、30 个定点拒绝和竞态。每个分区每遍最多 64 个条目，整次附加检查保守上限 2,048 个 32 位读。一次主机 O2 测试中，2、5、2 项的三分区夹具用 140 个读，中位 122 ns。84 个表项和每分区 64 个条目用 1,724 个读，中位 1,939 ns。数值不包含日志输出，不能换算实机总线开销。7 天模拟中的 WPSS 位图独立变化未增加 PMIC 轮询、发送或 MPSS 采样次数。

### C11 前级配置

test-peers.py 的 --local 在有本机 `packages/ColorOS-C11-stock/xbl_config.img` 时，先按 C11 OTA 清单摘要核对文件，再通过标准输入读取两个内嵌设备树。没有把分区内容写出、挂载或执行。没有此文件时明确跳过额外 32 组。两棵树分别位于文件偏移 0x30c 和 0xf604，SMEM 均为主版本 12、TOC 版本 1、最多 678 项。16 个非空分区合计 0x1b7000 字节，最后一条为空哨兵。

| 分区配置 | host0 与 host1 | 大小 | 缓存行 |
| --- | --- | ---: | ---: |
| part-01 | AP 0、ADSP 2 | 0x60000 | 32 |
| part-06 | AP 0、MPSS 1 | 0x7c000 | 32 |
| part-14 | WPSS 13、AP 0 | 0x40000 | 32 |

第二棵树的 /sw/glink/xport-smem-config/edge-03 指向 MPSS，FIFO 16 KiB、MTU 4 KiB、irq-out 为 2/0。/sw/smp2p 配置 16 项上限，MPSS 为 2/2。SSR 的 MPSS 配置对应子系统 4、主机 1、原因项 421、实例 0x12，slave-kernel 位 0、1、2、3 分别为 fatal、ready、proxy unvote 和 stop-ack。前级已包含 AP 侧 GLINK 配置，可解释为何只有描述符与发送区。无法据此判定实际分配者。模拟器按原配置复现参与者、区间大小、缓存行和方向，分区起始偏移仍为构造值。

/soc/pil 的 AutoStartImages 为空，RetailImages 仅列 ABL 和 ImageFv。FULL_MODEM 与 CORE_MODEM 均定义主镜像 PAS 4 和 DTB 0x26，存在配置不能证明它们在这次开机时执行。另有一个重要差异。前级把主镜像预留上限写为 235 MiB，结束于 0x99500000。实机导出的设备树和 C11 主镜像均止于 0x98200000。多出的 19 MiB 完整出现在 live.dtb 的 /memory 列表里。不得按前级上限扩展装载、清零或映射范围。

## C11 离线装载

[PlrC11Mdt.c](../port-full74/device/package/PlrC11Mdt.c) 和[接口](../port-full74/device/package/PlrC11Mdt.h)仅允许明确指定 PLR_C11_MDT_OFFLINE=1 的隔离编译。没有加入 boot、内核驱动或传输器。接口仅返回源偏移、目标相对偏移及长度。调用者须提供可信 SHA-256、在外部持有 14,248 字节工作区，并在使用所有偏移前保持输入不变。任何错误都使结果失效。

- [R58 分段器](../tools/stage-plr-mpss.py)的 PLR58OFF 为 66,043,904 字节，32 个成员。全包和各成员摘要、名称、顺序、边界、填充均检查。没有添加 MCFG、设备标识或 NV。
- 压缩到 MDT 内的首段和末尾签名元数据不另造文件。独立的 bNN 文件按 ELF 程序头中真实文件偏移提供只读稀疏视图。直接将 MDT 文件长度交给单文件 qcom_mdt_place 会错误拒绝段。现以实际构建使用的 Ace6T Adsp/QcomMdt.c 分别解析原 MDT 和稀疏视图，逐字节还原元数据，校验全部 30 个 PT_LOAD 段。主镜像第 26 段只清零 4,096 字节，恰止于 0x98200000。
- [主机测试](../tools/tests/r60/test-c11.c)只向带哨兵的进程内存写入。独立 [Python 复核](../tools/tests/r60/test-c11.py)用原始程序头和分片反算完整区域摘要，包含空隙和尾部。只读模拟原厂 mdt_loader.ko 的 qcom_mdt_get_size，未执行固件或安全调用。三组跨度一致。描述符 uses_elf64 用于转储格式，三份 MDT 实为 ELF32。

| 文件族 | 元数据字节 | 实拷贝字节 | 段内补零 | 段间保留 | Linux 4 KiB 跨度 | 对照区容量 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| modem_dtb | 4,044 | 84,432 | 0 | 0 | 86,016 | 524,288 |
| modem | 7,392 | 65,906,479 | 51,409 | 160,534,528 | 226,492,416 | 226,492,416 |
| ipa_fws | 4,204 | 19,592 | 14,560 | 0 | 36,864 | 40,960 |

ASan 和 UBSan 下 211 项拒绝路径通过，覆盖无效指针范围、工作区复用、目录损坏、成员摘要、摘要函数失败及尾填充。真实 arm64e iOS 18.6 编译配方独立产出对象，和固定 QcomMdt.o 部分链接成功，仅余栈保护、bzero、memcpy 等内核通用导入。没有签发 PAS 认证回执。

## 冷启动仍需满足的条件

[板级测试](../tools/tests/r60/test-c11-board.py)复核 C11 vendor_boot 内 5 个模块的固定摘要、ELF 重定位和指令位置，分别沿 selected.dtb 与 live.dtb 的 phandle 查到提供者。这里的偏移均相对对应模块的 .text。设备树静态引用、库中有调用点与本机成功执行须分别判断。

| 条件 | 已核实事实 | 后续阻塞 |
| --- | --- | --- |
| DMA32 | qcom_q6v5_pas.ko 在 0x2cd0 和 0x1d24 初始化 DTB 与主镜像，均从同一 +0x320 字段读取低地址要求。主元数据正常路径在等待启动后释放，DTB 另有 unprepare 释放路径 | 4 KiB 页分别需 1 页和 2 页，允许同时存活，不能共用同一页。音频已有 3 MiB 低地址堆，现有 ADSP 元数据分配允许 36 位地址。未来须独立申请、核验缓存一致性与释放条件 |
| DSM 归属 | C11 固定描述符只有索引 3、数量 1、独占 VMID 15。DSM1 为 0x84a00000 至 0x89b00000，DSM2 disabled。公开 B16 的数量 2 与此有差异 | R59 firmware.log 的 75 条早期分配记录证实合并 DSM 保留，未列与 PIL 重叠的早期项。缺逐页最终 EFI 地图、现有所有者与释放证据。不能按 Android 空闲内存推断 |
| RMTFS | client 1 共享区基址为 0，大小 4 MiB，两个设备树均无 guard-memory 和 vm-nav-path。msm_sharedmem.ko 的 0xe4 为动态分配，0x1b4 至 0x2f8 的源位图为 8，目标 VMID 3 和 15 均为 RW 6。0x30c 的 -EINVAL 分支仍可能继续注册 UIO | 与独占 DSM1 的权限不同。必须单独确认总线可达、共享成功和回收。没有触碰真实分区。仍缺经验证的本机只读副本及实际 [RAM 写时复制服务](R59-RMTFS.md)接线 |
| 供电与带宽 | [live.dts](../device/live.dts) 的 cx-supply 指向 cx.lvl，mx-supply 指向 **mss.lvl**，投票等级 0x180 和 0x140。XO 由 rpmhcc 提供。rproc_ddr 和 crypto_ddr 是独立互联。qcom_q6v5.ko 的 prepare 依次可见 ICC、QMP、IRQ 调用 | ADSP 中 lcx.lvl、lmx.lvl 和 0x100 等级不适用于本板基带。须核实真实 CMD-DB 等级映射、互斥、应答、超时撤销和共享资源的既有所有者 |
| 固件顺序 | 无额外 Q6 子设备。DTB PAS 0x26 初始化、装载，准备、DSM 分配、供电和带宽，再认证 DTB。主 PAS 4 初始化、装载、认证，随后等待启动 | 未实现许可完备的物理交付、PAS 调用和失败回收。等待超时不能自行释放仍可能由安全侧占用的页 |
| IPA 与 GPU | IPA GSI 范围为 [0x99590000, 0x9959a000)，随后的 [0x9959a000, 0x9959c000) 为 GPU ZAP。当前 arm_init.o 将 PAGE_SHIFT_CONST 置为 12 | 16 KiB 容器对齐不可用于扩大 GSI 物理范围。原厂 ipa_fws 只核布局，[IPA/GSI 数据面](R59-IPA.md)尚未验证 |

低地址模型核验分配前可用描述、分配后保留描述、分配收据、音频堆和地址冲突。2 组构造一致，35 组基础异常被拒绝。加入两棵设备树与 Mu 低 DDR 表的 77 个不同区间后共拒绝 112 组，包含那 35 组基础异常。合成坐标没有分配资格。除这些内存条件，仍需同代次真实请求应答、物理卡与应用状态、CommCenter 角色、运营商和 IMS 注册的独立证据。原生设备码弹窗、蜂窝数据和双向通话须分别验收。

## 供电、互联与 Memshare

[C11 资源检查](../tools/tests/r60/test-c11-resources.py)从固定摘要的原厂 OTA 仅读取 AOP 分区，在内存内校验两处 RV32 调用引用的表。另从 vendor_boot 检查 clk-rpmh、qnoc-alor、msm_memshare、heap_mem_ext_v01、qmi_helpers 五个模块。测试不执行固件、不发起投票，也不注册服务。

### 时钟与带宽

- AOP 文件偏移 0x2f3d8 与 0x2f406 附近的两个调用指向同一目标，分别引用 30 项 ARC 附带 600 字节等级数据和 30 项 BCM 附带 240 字节数据。用项目固定的 QcomRpmh.c 在主机执行六次纯查表。cx.lvl 的 0x180 对应索引 8，mss.lvl 的 0x140 对应索引 6。若按设备树属性名 mx-supply 误查 mx.lvl，0x140 会落到索引 8。clk-rpmh 把本板时钟 0 的父时钟关联到 xo_pad，后者关联 xo.lvl 的等级 3。运行时仍需核对实际 CMD-DB 及资源持有者。
- qnoc-alor 静态图含 231 个节点。rproc_ddr 从 llcc_mc 到 ebi，关联 ACV、MC0。crypto_ddr 从 qxm_crypto 经过 qns_a1noc_snoc、qnm_aggre1_noc、qns_gemnoc_sf、qnm_snoc_sf、qns_llcc、llcc_mc 到 ebi，另关联 CE0、SN2、SN0、SH1、SH0。图中关联无法独自推出投票值、先后顺序或实际流量。
- 当前 Ace6tAdsp.cpp 的 voteInterconnect 释放路径可撤回 CE0 和 LP0。CE0 同时出现在基带的 crypto_ddr 路径。两边尚无统一的持有计数和故障撤销规则。复制 ADSP 整套投票、在另一子系统运行时直接归零，都有干扰风险。

### AP 侧内存服务

msm_memshare.ko 的 0xa60 和 0xa78 分别调用 qmi_handle_init 和 qmi_add_server。服务号 0x34、版本 1、实例 1，经 qmi_helpers.ko 的 0xf30 组合为 QRTR 实例字段 0x101。重定位将 0x22、0x23、0x24 对应到分配、释放、查询大小三个处理函数，七份 QMI 结构逐字段复核。该模块的接收参数为 32 字节，另有 7 字节 QMI 头。释放请求的内核结构为 1,048 字节，最多 64 个地址项。每项线长 12 字节，结构步长 16 字节。传输能力不能从内核结构容量推导。

| 客户端 | ID | 配置 | 归属条件 |
| --- | ---: | --- | --- |
| gps / ftm | 0 / 2 | 0 字节，只有 gps 标注启动时申请 | 不能回报成功分配 |
| diag | 1 | 按需 5 MiB | 未标 shared，模块目标为 VMID 15 |
| qmc_dma | 5 | 按需 16 MiB | shared，单独引用 qmc_dma_mem |
| qmc_cma | 6 | 按需 4 MiB | shared |
| ims_1 / ims_2 | 7 / 8 | 按需各 1 MiB | shared |

两份设备树均给出以上七个客户端。按需配置合计 27 MiB。shared 分支的目标为 VMID 3 与 15，权限均为读写。qmc_dma_mem 由动态可复用 DMA 池提供，4 MiB 对齐，alloc-ranges 从 0 开始且长度为 0xffffffff，无固定 reg。它和 RMTFS 4 MiB 共享区、system_cma 36 MiB、两份低地址元数据各自独立。另有 MPSS 上的 QMC_DMA_LINE、QMC_CMA_LINE、Ims_dc_sub1、Ims_dc_sub2 四条 GLINK 静态通道配置。

当前 [PlrMpssPong 的本地服务许可](../port-full74/device/package/PlrMpssPong.hpp)只覆盖 RMTFS 和文件服务，尚无 0x34。现有证据只能说明 Android 端支持这项服务。没有观测到本机固件发起分配、释放或查询，也无法据此归因 R59 缺入站项。未来须逐一核实来源、租约、可达性、共享回执和重启后的回收。不得按配置容量直接分配或虚构地址应答。

### Memshare 隔离实现

[PlrC11Memshare.c](../port-full74/device/package/PlrC11Memshare.c) 和[接口](../port-full74/device/package/PlrC11Memshare.h)只有在显式定义 PLR_C11_MEMSHARE_OFFLINE=1 时才可编译。它们没有接入启动、服务公布、内核或真实数据发送。模块负责解析请求、核对调用方提供的凭据、管理租约记录和构造回复。它不分配物理内存、不调用安全固件，也无法从一份输入结构自行证明内存所有权。测试凭据仅在主机进程内构造。

1. 单一工作线程在栈外持有 8,800 字节状态。bind 要求有效代次、会话、单调时间与截止时间，另需独立确认的 MPSS 边、QRTR 远端和本地端口。低 DDR 的 77 个已知排除范围合并为 16 段。还必须提供动态排除表与逐客户端专用窗口。没有把静态表空隙当作可用内存。
2. begin 只收同一来源的 QMI SDU，解析分配、归还和容量查询。试验范围限制在 32 字节请求体、单连续区间、显式客户端与处理器。分配请求的 4 个必需字段占 28 字节，另可容纳 1 字节连续性标记及其 TLV 头。附加对齐枚举超出此限制，明确拒绝。无有效来源、空请求、重复字段、未配置客户端、0 字节、超额、无对应租约或旧事务均不签发请求凭据。
3. finish 必须匹配原计划、地址窗口和时序。查询仅返回经实测的可用大小。分配必须有覆盖整个取整页的动态租约、清零、缓存和权限转移凭据。共享客户另需 GLINK 登记，与原厂 0x10d0 调用对应。确认归还前要求客户端、起始地址、原始字节数、租约标识和回收回执一致，共享客户还要求撤销 GLINK 登记。原厂 0x14f4、0x16bc、0x16f4 分别对应撤销、权限归还和释放，目标为 VMID 3、权限 7。
4. 明确未发生任何转移的拒绝可构造失败回复。无效回执、到期或状态不明须隔离整个会话，不能自行释放仍在使用的页。返回结果必须由调用方检查。每个代次只接受非零且未用过的事务号，单个客户端的分配序号必须递增，同代不重用已归还地址。以上是当前保守实现的限制。真实传输仍需另行处理断连、重试、复位回收和共享资源协调。

[主机测试](../tools/tests/r60/test-c11-memshare.c)覆盖五个非零容量客户端、30 组请求与响应、65,535 个非零事务号和 65,755 次计数拒绝，后者包含 65,536 次完整事务空间重放或零号拒绝。另用两端带哨兵的 3 MiB 主机缓冲验证取整和释放。QMC_DMA 只核准构造的 3 MiB 窗口，16 MiB 请求会被拒绝。

[独立复核](../tools/tests/r60/test-c11-memshare.py)在隔离内存运行 C11 qmi_helpers.ko 的纯 qmi_decode、qmi_encode 函数，使用 heap_mem_ext_v01.ko 的七份真实字段表，按字段校验 60 条正常构造的请求与回复并逐字节重编码。仅在模拟器中提供 memcpy 与线程栈，不进入驱动处理函数。目标端分别用 QcomMdt.c 和 PlrBattery.cpp 对应的 arm64e 编译配方构建 C 实体和 [C++ 调用接口](../tools/tests/r60/test-c11-memshare-caller.cpp)。独立 ld -r 链接后仅余栈保护和 bzero。没有实机通信、成功分配或认证证据。

## 日志边界与复跑

[蜂窝审计](../tools/check-plr-cellular.py)保留 logs(raw, live=False) 的八类统计。主计只认 xnu.log，live.log 单列展示。FXUI 用 plrui.Messages.feed 重组，FXLOG 按发送进程标签分类。正文中的 SIM、QMI、进程名仅记入独立引用计数，不能生成内核 exec 或看门狗事件。单行 4,096 字节、单条界面消息 64 KiB，超限整条丢弃并统计，磁盘残行不计为完成事件。只输出固定标签、行号和聚合值。不要分享本地原始捕获。

从仓库根目录执行。基础测试需要固定 Ace6T 源码和 Clang。完整检查另需本地 C11 vendor_boot、两份 DTB、Mu 表、dtc 与 lz4、带 Unicorn 的现有 Python 环境，以及已完成的 arm64e 构建。PLR58OFF 缺失时可先用本机原厂 C11 OTA 执行 `work/venv/bin/python -B tools/stage-plr-mpss.py --prepare`，留在 work 私有目录。以下命令不向手机发送数据。

```sh
python3 -B tools/tests/r59/test-evidence.py --require-archive
python3 -B tools/tests/r60/test-mpss.py --local
work/venv/bin/python -B tools/tests/r60/test-peers.py --local
work/venv/bin/python -B tools/tests/r60/test-fifo.py --local
work/venv/bin/python -B tools/tests/r60/test-c11.py --local --target --archive work/full74/out/9cd56ad020ba9e18
work/venv/bin/python -B tools/tests/r60/test-c11-resources.py --local
work/venv/bin/python -B tools/tests/r60/test-c11-memshare.py --local --target
work/venv/bin/python -B tools/tests/r60/test-cell-stream.py --local --stress
```

缺少本地历史档案时，去掉 --require-archive 仅核对 R59 清单，缺少源文件字节会明确标记跳过。test-c11.py 的 --target 只使用本机受信任的编译配方，产物位于临时目录。test-c11-resources.py 另需 packages/PLR110_17.0.1.200_CN01_C11.zip 和现有 work/update_metadata_pb2.py。test-cell-stream.py 的 --stress 在内存中分别生成两路 32 GiB 长行输入，验证有界处理，不代表实际采集量或真机吞吐。
