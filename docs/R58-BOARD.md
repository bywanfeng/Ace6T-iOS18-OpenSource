# PLR110 的 C11 基带内存与独立固件交付

**C11 的 MPSS 只分配 DSM1。** 把 OnePlusOSS 公开分支里两段 DSM 的配置直接搬到 PLR110，会把 Android 已列为 System RAM 的 DSM2 也算进去。R58 已离线核对原厂模块、设备树覆盖、固件边界和启动归档。没有运行设备、执行 PAS、写 NV 或验证读卡、通话和 `*#06#`。

## 为什么两份设备树仍引用禁用节点

[OnePlusOSS 的 alor.dtsi](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/oneplus/sm8845_b_16.0.0_ace_6t/kernel_platform/qcom/opensource/devicetree/qcom/alor.dtsi#L3168-L3189) 的五个内存引用按零起始索引依次为主固件、DTB、system_cma、DSM1 和 DSM2。[平台保留表](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/oneplus/sm8845_b_16.0.0_ace_6t/kernel_platform/qcom/opensource/devicetree/qcom/alor-reserved-memory.dtsi#L137-L165) 的默认 MPSS 为 235 MiB，DSM2 默认启用。C11 的 DTB 4 和这两项默认值相符。DTBO 0 的 fragment@23 保留五个引用，fragment@24 缩小 MPSS 并禁用 DSM2。重放覆盖后的 selected.dtb 与现存归档逐字节一致，和 live.dtb 的关键资源按 phandle 分别解析后相符。两者的 MPSS、DSM2 编号分别为 0xa5、0xa8 和 0x69d、0x69e，不能跨树复用编号。

[Ace 6T 驱动](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8845/blob/oneplus/sm8845_b_16.0.0_ace_6t/drivers/remoteproc/qcom_q6v5_pas.c#L3094-L3112) 和 [15R 驱动](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8845/blob/oneplus/sm8845_b_16.0.0_oneplus_15r/drivers/remoteproc/qcom_q6v5_pas.c#L3094-L3112) 的公开版本均从索引 3 取两项。分配循环逐项解析地址，未按节点状态过滤。两个分支的驱动、MDT 装载器及两份 DTSI 各自逐字节相同。该结论仅覆盖本次固定摘要对应的四个文件。

C11 OTA 的 vendor_dlkm 给出了更具体的答案。[解析器](../tools/plr_c11_memory.py) 从只读内存中的 ext4 取出 `lib/modules/qcom_q6v5_pas.ko`，在 ELF64 的 OF 匹配表找到 `qcom,alor-modem-pas`，沿 AArch64 ABS64 重定位定位 `alor_mpss_resource`，再核对两条固件文件名引用。依据公开 LP64 结构布局，120 字节描述符的 +96、+100 分别为 **3 和 1**。其它字段也匹配，包括崩溃 SMEM 421、PAS 4、DTB PAS 38、非共享、VMID 15 和 DMA32。由此可解释引用仍在而 DSM2 不参与分配。静态描述符不能证明某次启动后的安全世界实际归属。

| 区域 | C11 半开区间 | 归属证据和约束 |
|---|---|---|
| DSM1 | [0x84a00000, 0x89b00000) | 81 MiB，启用、no-map。C11 分配列表仅此项 |
| DSM2 | [0x89b00000, 0x8a980000) | 14.5 MiB，保留 no-map 属性但已禁用。Android iomem 从 0x89b00000 到 0x8aa00000 全列为 RAM，含末尾 512 KiB 间隙 |
| MPSS | [0x8aa00000, 0x98200000) | 216 MiB，原默认范围末尾 19 MiB 已成为 System RAM |
| MPSS DTB | [0x99500000, 0x99580000) | 512 KiB，独立于主镜像 |
| IPA FW | [0x99580000, 0x99590000) | 64 KiB，不能并入 DTB 或 GSI |
| IPA GSI | [0x99590000, 0x9959a000) | 40 KiB，本次只检查 ipa_fws 的布局 |

Mu 的 macanPkg/Library/MemoryMapLib/MemoryMapLib.c 合并保留两段 DSM，并把 [0x8aa00000, 0xa4e00000) 列为 PIL_Reserved。历史 R56+ 的 firmware.log 第 17 行证实 DSM 整段为 EFI 保留。PIL 属于平台表中的 MEM_RES，日志没有提供同等粒度的运行时归属证明。Android 的可分配区间不能当成 Mu 的可分配区间。这里没有授权从 DSM2、PIL 或区间缝隙中取页。

## 认证前置条件与固件边界

[公开驱动的 load 和 start 路径](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8845/blob/oneplus/sm8845_b_16.0.0_ace_6t/drivers/remoteproc/qcom_q6v5_pas.c#L685-L1040) 先准备和放置 DTB，随后准备 Q6、分配 DSM、启用供电时钟和带宽，先认证 DTB 0x26，再准备、放置、认证主镜像 4，最后等待 ready。普通停止路径先关闭 4 再关闭 0x26。C11 模块的 CALL26 重定位与这个顺序一致。共享函数还含子设备路径，不能把其中所有调用点都计作该板实际调用。原厂描述符的子设备数为零。

[MDT 装载器](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8845/blob/oneplus/sm8845_b_16.0.0_ace_6t/drivers/soc/qcom/mdt_loader.c#L210-L270) 按可重定位标志处理映像，并把 DMA32 要求传给 PAS 元数据分配。设备树索引 2 是动态可复用的 36 MiB CMA，4 MiB 对齐，有低地址分配限制，没有静态 reg。R57 的 [DarwinBoot](../work/full74/fw/DarwinBoot-PLR.c) 另有 3 MiB AudioPdHeap 低地址申请。基带若要接入，须另行证明专属 DMA32 页、缓存一致性、排除音频等现有分配、生命周期及失败回收。高地址传输缓存没有 DMA32 资格。

| 文件族 | MDT 字节 | PT_LOAD 文件字节 | 段内清零 | 按 4 KiB 计算跨度 | 余量 |
|---|---:|---:|---:|---:|---:|
| modem_dtb | 4044 | 84432 | 0 | 86016 | 438272 |
| modem | 7392 | 65906479 | 51409 | 226492416 | 0 |
| ipa_fws | 4204 | 19592 | 14560 | 36864 | 4096 |

主镜像中另有 160534528 字节的段间空隙。第 26 段位于 0x981ff000，文件长度为零，内存长度 4096，正好顶到 0x98200000。原厂不存在 modem.b26。对该段增加一字节、移动一字节、重叠、错误哈希、截断或补造 b26 都会被测试拒绝。

## 38 个原有传输段与固件的独立性

- R56+ 归档的提交记录、启动镜像摘要、FAT、ADT、USB 日志和 XNU 收件记录已互相校验。stage 0x41 显示 XNU 使用 [0x8c0004000, 0x9c0004000)，ADT 描述从 0x8c0000000 开始的 5 GiB 首个内存区，实际管理 4 GiB。注意高地址多一位十六进制数。R56+ 和 R57 的 ADT 都没有额外开放低地址的 darwinboot-memory-outside。
- R56+ 逐项核对 8262 个请求、传输返回、设备累计收件和末尾回执，38 个原镜像共 8659980407 字节。从首个 request 到最后 device_rx 为 357.102 秒。XNU 日志有卷接收成功记录。没有逐页的实机 EFI 终态地图。
- 原厂三个固件族也恰有 38 个文件，和原有系统卷传输没有编号关系。每个 MDT 都等于本族 b00 加末尾哈希段。去除六个重复项后剩 32 个成员、66026143 字节。主机内存原型使用独立目录、逐成员 SHA-256、固定全包摘要、16 KiB 尾部对齐，共 **66043904 字节**。不导出固件。若使用 1 MiB 块约 63 块，按历史平均速率估算额外 2.723 秒，未测量新协议耗时。
- R57 预备包的 addon 为 40088296 字节，当前脚本上限 43007120，只余 2918824。固件不能按原样追加。PLR18USB v1 固定 38 个只读镜像加两个可写对象，ADT、回执及 [XNU 映射检查](../port-full74/device/package/PlrCarveCheck.c) 均受原契约限制。
- [主机 C 测试](../tools/plr-mpss-memory-host.c) 直接调用原版 PlrPoolLimit、PlrAllocate、PlrSeal、PlrEncodeCarveouts、PlrRollback。模型使用 [0x8c0000000, 0xbe0000000) 两个高地址区和实际 XNU 窗口。先独立扣除固件对象后，再按原 40 槽分配并封存，模型余量从 193904640 减到 127860736 字节。还验证了分配中断、预算不足、低地址误入、篡改槽用途及第 41 槽的拒绝。ASan 与 UBSan 检查通过。
- 模型假定两段高地址内没有其他碎片。真实实现仍需单独协商版本、独立只读对象、接收摘要、会话与回执绑定、最终 EFI 地图验证、安全释放及专用访问权限。不能以固定物理地址替代分配，也不能把主机原型直接交给现有接收器。没有修改启动协议、主包或 XNU。

## 复核

仓库根目录、Python 3.10+ 和 clang 足以运行公开部分。无私有输入时，第一条运行 C 模型，第二条通过六项公开测试并跳过六项 C11 测试。

```sh
python3 -B tools/check-plr-mpss-memory.py
python3 -B tools/tests/r58/test_plr_mpss_memory.py
```

完整复核采用私有本地材料。各开关可以分开使用。以下两个变量为本地归档目录的 16 位标识，来源见 [R57 结果](R57-RESULTS.md)。使用时将公开源码目录传给 PLR_OSS_DIR。

```sh
work/venv/bin/python -B tools/tests/r58/test_plr_mpss_memory.py --ota
work/venv/bin/python -B tools/check-plr-mpss-memory.py --ota --board \
  --run "$PLR_R56_ARCHIVE" --staged "$PLR_R57_ARCHIVE" --sources "$PLR_OSS_DIR"
```

- `--ota` 需要 work/update_metadata_pb2.py、匹配的 protobuf 和本地 packages/PLR110_17.0.1.200_CN01_C11.zip。程序核对固定元数据、操作数据和两个完整分区的 SHA-256，仅在进程内解析。此次另行核对整个 ZIP 摘要为 `d7ba9fe8abd3393f9d4919193a637fa1240a305753066af3c9daa728ef3a7179`，与现有签名审计报告相符。该开关不重新验证厂商签名。
- `--board` 需要 work/dtc-1.8.1、work/trees 中的 base-4.dtb、overlay-0.dtbo、selected.dtb，以及 device/live.dtb、device/iomem.txt 和本地 Mu 平台源码。
- `--run` 与 `--staged` 使用 [原有归档读取器](../tools/check-plr-cellular.py) 和 work/payload/mtools-4.0.50/mcopy，分别核对已运行归档和预备包。不能用预备包证明实机结果。
- `--sources` 只读八个已下载的公开源文件，分别以 ace_6t- 和 oneplus_15r- 为前缀，后接 qcom_q6v5_pas.c、mdt_loader.c、alor.dtsi、alor-reserved-memory.dtsi。使用上文两分支和相同相对路径。四组固定 SHA-256 在[检查工具](../tools/check-plr-mpss-memory.py)中。工具不联网。
- 本次完整命令和 12 项测试通过。测试没有读取用户身份、SIM、NV，未进行射频或设备操作。读卡、通话、设备码展示和基带上线仍待独立实机证据。
