# PLR110 C11 运营商配置与只读 TFTP 检查

**C11 中找到 433 个软件配置和 105 个硬件配置。** 软件主索引逐项命中。硬件主索引有 105 行写错了文件尾名，全部无法直接命中。R58 离线工具在主机内存里校验文件，提供只读请求解析和受限切片。没有启动 TFTP、公布 QRTR 服务、选择运营商、写 NV、访问手机或修改启动包。尚无 PLR110 调制解调器实际请求这些文件的记录。

## 原厂证据

[清单工具](../tools/check-plr-mcfg.py) 复用 [C11 分区校验](../tools/plr_c11_memory.py)，只从本地完整 OTA 的 modem 镜像中读取配置。核对固定元数据、操作与分区摘要后，在进程内解析 FAT16，校验两份 FAT、长文件名次序与校验和、文件长度、重复路径及重复占用的簇。只遍历 `/image/modem_pr/mcfg/configs/` 的两个配置族和其中的 generic 子树，不进入 rfs_config、其他固件目录或 EFS。

| 本次核对的文件 | C11 结果 |
|---|---|
| mcfg_sw.mbn | 433 项，共 20968372 字节，mbn_sw.txt 433 条逐项精确命中 |
| oem_sw.txt | 413 条均存在。China 子组仅 CMCC、CU、CT 各一条 OPLUS 商用配置 |
| oem_sw_lab.txt | 23 条均存在，解析时作为排除清单 |
| mcfg_hw.mbn | 105 项，共 8901200 字节 |
| mbn_hw.txt | 105 条全以 mcfg_sw.mbn 结尾。按原文查询命中 0 条 |
| oem_hw_*.txt | 22 张表合计 110 条，去重后命中 101 个硬件配置。另有 4 个未被这些表引用 |

本次复核范围是 538 个 MBN 和 26 份索引。清单工具按路径排序，对原始绝对 FAT 路径、字节数、文件 SHA-256 以空格分隔并在每行末尾加 LF，固定软件与硬件两份清单的摘要。范围不包括全部厂商附加文件，不能从硬件目录名称推定当前 PLR110 的项目号、射频变体或实际配置。硬件主索引没有经过自动纠错或别名映射。

## 离线读取策略

[PlrMcfgReadOnly.hpp](../port-full74/device/package/PlrMcfgReadOnly.hpp) 对路径逐字节、区分大小写进行完整比较。唯一接受的根为 `/readonly/firmware/image/modem_pr/mcfg/configs/mcfg_sw/`。只有以下五个相对路径可获得读取计划。

| 相对路径 | 字节 |
|---|---:|
| mbn_sw.txt | 25231 |
| oem_sw.txt | 23696 |
| generic/China/CMCC/Commercial/OPLUS_Volte_OpenMkt/mcfg_sw.mbn | 78896 |
| generic/China/CU/Commercial/OPLUS_VoLTE/mcfg_sw.mbn | 83160 |
| generic/China/CT/Commercial/OPLUS_VoLTE_OpenMkt/mcfg_sw.mbn | 99008 |

三份 MBN 同时存在于软件主索引和 OEM 索引，并限定为 China、Commercial、OPLUS，排除实验室索引。软件主索引中的 China 分组共有 CMCC 11 条、CT 9 条、CU 3 条。把其中三条纳入主机测试属于基于本地清单的保守范围，不代表已确定用户 SIM、实际网络或设备需要的完整集合。允许读取索引本身不会递归放开它引用的配置。五份文件合计 309991 字节，各自固定长度与 SHA-256。加载这五份配置需要额外的私有只读交付，[R58 的基带固件容器](R58-BOARD.md) 尚未包含它们。

- 只解析大端 RRQ 1 和 octet 模式，路径从第 2 字节偏移开始。最多接受 512 字节请求和 255 字节路径。拒绝 WRQ、DATA、反序操作码、路径别名、大小写替换、额外尾部、空字段、未知与重复选项。
- 选项限 blksize、tsize、seek、rsize、wsize、timeoutms，按无符号十进制逐位检查溢出。默认块为 512，主机规划上限 4000，假设单块窗口。不会由此推定真实链路可用的块长或窗口。
- 只返回固定表项编号和边界明确的读取范围。调用方须提供生命周期稳定的不可变缓冲和可信 SHA-256 实现。checkedSpan 每次核对整文件再返回切片，失败会清空输出。没有文件系统路径拼接、写回、联网或设备访问代码。

## 社区对照

- [omamobile 的 OnePlus dodge 说明](https://github.com/derekross/omamobile/blob/73b1ab7018082dfc0bc8adde093ff7330c97225f/device/dodge/modem/README.md) 与 [服务文件](https://github.com/derekross/omamobile/blob/73b1ab7018082dfc0bc8adde093ff7330c97225f/device/dodge/modem/omamobile-tqftpserv.service) 将 MCFG 分发与 RMTFS 分开，并要求显式启用。dodge 的平台是 SM8750。此处没有照用其存储副本和启动方式。
- [linux-msm/tqftpserv](https://github.com/linux-msm/tqftpserv/blob/master/README.md) 描述只读虚拟路径映射和读写临时目录。PLR110 主机原型只采纳只读根，禁止动态目录回退。
- [Fuxi 的协议层](https://github.com/ljhhkx529/QcomBaseband/blob/919ac5df06e4b7ac921d0f834c1a0853b2b160c7/drivers/QcomBaseband/platform/fuxi/fuxi_tftp.h) 提供 RRQ 格式、QRTR 服务 0x1000、版本 1 和 3、分块与流量控制经验。其兼容操作码、写请求和额外路径行为均未启用。不同板的上线记录不能替代 PLR110 真机证据。

## 复核命令

在仓库根目录使用 clang++ 和 Python 3。macOS 使用 CommonCrypto，Linux 测试程序使用 OpenSSL 的 libcrypto。后两条命令还需与 [R58 板级检查](R58-BOARD.md) 相同的 C11 OTA、protobuf 和 work/update_metadata_pb2.py。

```sh
python3 -B tools/check-plr-mcfg.py
work/venv/bin/python -B tools/check-plr-mcfg.py --ota
work/venv/bin/python -B tools/check-plr-mcfg.py --ota --inventory
```

[回归程序](../tools/tests/r58/test-mcfg.cpp) 启用 ASan 和 UBSan。无私有输入时通过 1591 个断言。完整 C11 通过 3908 个断言，包括 564 个真实候选路径中 5 个允许、559 个拒绝，另有截断、整数越界、最后一个字节、篡改文件、读取范围以外的数据损坏和错误文件编号等检查。只有 opt-in 的 inventory 输出相对配置路径、尺寸、散列与策略状态。整个过程不导出固件字节。

这一轮只覆盖配置清单与只读边界。尚缺 PLR110 的实际请求序列、按板型确认的硬件配置、独立只读缓冲交付、QRTR 连接与会话收发。基带注册、读卡、设备码和电话仍未实机验证。
