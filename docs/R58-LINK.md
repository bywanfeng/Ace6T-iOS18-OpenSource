# R58 基带通道和可复验边界

本轮分为启动包内的只读观测、两端内存中的协议回归、独立的 arm64e 内核链接，以及本机私有的原厂固件交付演练。四项都不会提供真机成功证据。

## 包内观测

PLR110 的 C11 设备树指明 AP 与 MPSS 的 SMEM PID 为 0、1，SMP2P **入站 435，出站 428**。R59 勘误见[原厂索引定义](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8845/blob/oneplus/sm8845_b_16.0.0_ace_6t/drivers/soc/qcom/smp2p.c#L116-L117)。历史 R58 包将两项颠倒，不能用其采样判断 MPSS 就绪。板级事实和 DSM 归属差异见[内存复核](R58-BOARD.md)。[构建适配](../port-full74/device/scripts/plr_peripherals.py)只给原有 PMIC 工作线程生成单独的类型，使用已映射的 2 MiB 窗口。不会重新打开远端 1、分配条目、取硬件锁、推进队列指针、敲门铃或确认重启。无法取得映射时尝试记录一次窗口错误。若电源线程未启动，可能完全没有样本。

[观察器](../port-full74/device/package/PlrMpssSnapshot.hpp)只遍历 AP/MPSS 未缓存的条目头，查找入站 slave-kernel。每次最多检查 84 个分区、512 项和 16 个 SMP2P 名称。两次读取的摘要必须一致。只检查未缓存表时，单凭没有发现条目无法断言 MPSS 未启动。首轮在原电源线程开窗后执行，再按约 1、2、3、4、14、24、34、44、54 秒观察。线程提前结束或忙碌时可能缺项或延后。

| PLR MPSS v1 字段 | 含义 |
| --- | --- |
| sample | 0 至 9，同一份 XNU 日志中仅接受递增样本 |
| result | 0 读到稳定条目。1 映射不可用，2 表头错误，3 未发现分区，4 分区非法，5 条目错误，6 未发现入站项，7 SMP2P 入站无效，8 没有内核条目，9 观察期间变化，10 尚有未扫描的缓存区 |
| items | 掩码 1、2、4、8、16 分别表明出站、入站、GLINK 描述符、TX、RX 的条目头存在。没有检查队列内容 |
| state | 仅 result 为 0 有效。掩码 1、2、4、8、128 依次是 fatal、ready、handover、stop-ack、shutdown-ack |
| restart | 仅记录 RESTART_DONE 握手位。静态电平不能换算成重启次数，也不能证明认证完成 |

[归档检查](../tools/check-plr-run.py)只在核实镜像与回执后读取 xnu.log，保留无效样本数量。遇到 ready 与 fatal 并存不自动接管，超时不触发冷启动。活性还要由同代次的真实响应确认。不要使用就绪位、CommCenter 看门狗、网卡出现、模拟响应或静态证明推断已读卡。

## 独立控制链路

[专用 GLINK](../port-full74/device/scripts/plr_mpss_link.py)从已锁定的同板源码派生独立符号，原 SOCCP、ADSP、WPSS 使用的实现不变。两端各有私有队列和 69,632 字节接收区，按 C11 的五个 2,048、三个 8,192 和两个 17,408 字节接收缓冲分配。分片长度不一致、孤立续片、失去接收额度时停止这条链路。当前单片发送上限 8,176 字节，独立 QRTR 解析上限 4,096 字节净载荷，四种查询都只需 7 字节 QMI 请求。三种限额用途不同。

[查询端](../port-full74/device/package/PlrMpssLink.hpp)预期由单一调用方在一条**新建且确认归属**的链路上轮询。测试使用的 C 初始化函数会归零所拥有的 FIFO 索引，不得对手机上未知初态的链路调用。HELLO 要等通道开放且发包真正成功。队列满时保留未发事务，超时使用单调的 64 位毫秒计数。服务删除、换端点、BYE 和断链会撤销相应观察值。只对有效来源的确认请求排队 RESUME_TX。接收端处理完成后擦除其私有缓冲中的完整消息，断链擦除整个私有接收区。

- [UIM](R58-MPSS-PROTOCOL.md) 处理逻辑应用和物理卡槽。主动上报与同事务应答区别计数。先收到通知时，未发送的请求仍排队，已发送的关联事务被撤销。
- [DMS Get IDs](https://github.com/linux-mobile-broadband/libqmi/blob/main/data/qmi-service-dms.json) 0x0025 只报告目标字段是否存在，跳过内容。无法由此认定标识有效或系统短码可用。
- [NAS Get Serving System](https://github.com/linux-mobile-broadband/libqmi/blob/main/data/qmi-service-nas.json) 0x0024 只读注册和 CS、PS 附着状态，校验接口数组长度。没有请求 online、承载、入网、发短信或拨号。
- [QMUX 入口](R58-QMUX.md) 在主机自有队列中管理 CTL、CID、客户端及事务号。仅产生本地控制回复和内部结果结构。完整的 Apple / CommCenter 数据交付、通道权限、异步完成、IMS 与双向音频仍缺失，见[链接审查](R58-BRIDGE.md)。

```sh
# 需要同板固定依赖，仅操作主机内存。
bash tools/tests/r58/test-link.sh
bash tools/tests/r58/test-qmux.sh
# 需要本机完整且静止的 22G100 构建。使用实际编译参数及链接清单，检查符号后销毁临时产物。
python3 -B tools/check-plr-mpss-link.py
```

独立链接验证会核对原内核、PlrTouch 归档和 collection，再把专用通道、查询、QMUX、RMTFS 覆盖层和 MCFG 解析接口链接到一次性内核副本，检查专用和原始 GLINK 符号共存。副本没有注册服务，也不输出给设备。

## 原厂固件交付演练

```sh
# 首次需要本机 C11 OTA 及 protobuf。重复运行只核对已生成的文件。
work/venv/bin/python -B tools/stage-plr-mpss.py --prepare
python3 -B tools/stage-plr-mpss.py
```

[独立交付工具](../tools/stage-plr-mpss.py)只在 work/r58-scratch/firmware/c0ad076a45bd7ed6/ 保存 PLR58OFF.bin 和 blocks.json。32 个有效成员含 modem、modem_dtb、ipa_fws，原厂主映像的第 26 段仅零填充。容器 66,043,904 字节，按 1 MiB 分成 63 块。核对每块和整包摘要，拒绝错位、短块、越界、损坏、重复和早结束。接收不完整时丢弃临时缓冲，完成时重新解析全部成员。未修改原有 38 个卷传输文件、固件槽表或物理内存。这个容器不含 MCFG 和 NV。

[MCFG 服务模型](R58-MCFG.md)另计 309,991 字节的五项只读配置。尚无依据替设备指定硬件配置或运营商。[RMTFS 覆盖层](R58-RMTFS-RAM.md)仅使用合成扇区，本轮没有读取实际 NV 或备份。实机缺口包括本机合法只读来源、匹配标签和大小、RMTFS 动态共享区、低 4 GiB 受保护的认证元数据页、IPA 承载和故障回收。以上任一条件不明都不能用假响应补齐。
