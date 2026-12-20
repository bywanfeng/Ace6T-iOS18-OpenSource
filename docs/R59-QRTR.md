# R59 单一 MPSS 通道与 Pong QRTR

## 适配边界

[PlrMpssPong.hpp](../port-full74/device/package/PlrMpssPong.hpp) 连接 R58 生成的 C11 GLINK 和 [PongModemQrtr.cpp](https://github.com/Chengdong-Yu/pong-baseband/blob/817a2854bec6dad7a70ad6456dac1ad3274ca345/PongModemQrtr.cpp)。[源码适配脚本](../port-full74/device/scripts/plr_mpss_pong.py) 核对固定提交的两个文件，切换内核字符串头，显式初始化流控代次，删除上游登记追踪、通话和缺失服务打印。Pong QRTR 源码标注 BSD-2-Clause-Patent，归属见[上游许可证](https://github.com/Chengdong-Yu/pong-baseband/blob/817a2854bec6dad7a70ad6456dac1ad3274ca345/LICENSE)。[随附许可证](R59-Pong-LICENSE.txt)适用于生成的协议引擎。工具不附带上游实现或固件。

- 由 [PlrMpssOwner.hpp](../port-full74/device/package/PlrMpssOwner.hpp) 提供已授权且独占的 GLINK、既知的本地与对端节点、启动代次和策略。默认关闭，缺少回调、对端不明、环形队列无效、通道已占用时拒绝接入。传输对象必须在静态区或堆上零初始化，并比回调生存得更久。
- 只注册一个 IPCRTR。禁止在同一实例上运行旧 `Link::poll`、上游 `PongModemControl` 或第二个 GLINK 读者。已初始化的 FIFO 不会再次初始化。每个工作线程独占自己的传输对象、事务表、接收池和 Pong 工作区。
- `poll()` 先调用实际的 `plr_mpss_glink_poll`，再驱动上游 QRTR。只有 GLINK 收齐所有片段才把报文交给 Pong。回调结束前清除本次私有接收区。GLINK 的 RX_DONE 和 QRTR 的 RESUME 是两种不同确认。接收期间的 QRTR 发送返回 EAGAIN，Pong 通过自己的待确认队列重试 RESUME。业务请求由上层保留并在后续轮询重试，不能递归发送。
- `send` 和原生直接调用 `pong_modem_qrtr_send` 最终都通过 `PongHooks::allow` 和 `plr_mpss_glink_send`。回调中的成功表示目标 GLINK FIFO 已实际接收整包。忙时不创建请求记录，不消耗发送信用。没有用定时器推定确认。最大 GLINK 接收包为 17,408 字节。发送仍受 FIFO 半长、目标 intent、各协议上限约束。上层查询解析器另有 4,096 字节上限。
- 仅允许绑定对端。检查 QRTR v1 长度、控制包内部节点、服务端口和 QMI 消息边界。应答还需匹配已成功发出的本地端口、对端端口、事务、消息号。业务层校验超时、代次、返回值、具体 TLV 和有效期。服务撤销、端口重分配或断开会撤销对应路由。DEL_CLIENT 调用 `clientGone` 清理文件服务的旧回复。BYE 后不主动重复发送 HELLO。上层在掉线后使旧租约失效。

| 方向 | 允许范围 |
| --- | --- |
| 本地 0x5001 | UIM 服务 11 的 0x2f 和 0x47，无参数。允许接收 0x32、0x48 通知。 |
| 本地 0x5002、0x5003 | DMS 服务 2 的 0x25、NAS 服务 3 的 0x24，无参数。接收原始应答只在回调期有效，日志不含用户信息。 |
| 本地 0x5004 | WDA 服务 0x1a 的 0x21。仅无参数或单个 0x10、长度 8、类型 4 的端点描述。上层还需验证具体接口及已有 IPA 证据。DPM 0x2f 仅用于发现，不发 OPEN。 |
| 本地应答 | RMTFS 14/1 在 0x102，TFTP 4096/1 在 0x4003，可显式启用 4096/3 在 0x4004，传输端口为 0x4010 至 0x4013。先注册再由实际服务策略逐包核准。 |
| 可选原生客户端 | 默认不提供 CBQ 范围。显式传入已核实的 CBQ 范围后才允许对应端口和 NAS 0x130、0x131，同样受上述只读方法和策略限制。 |

## 与 Apple 服务的分界

[上游服务](https://github.com/Chengdong-Yu/pong-baseband/blob/817a2854bec6dad7a70ad6456dac1ad3274ca345/PongBasebandService.cpp#L813-L1006) 的 `pong_baseband_transport_start` 要求真实 HELLO 和至少一个服务，不能仅凭通道建立就发布。后续新增或撤销端点由 `pong_baseband_transport_server` 维护。入站 `pong_baseband_transport_receive` 先分发 NAS 双端口，再核对 CBQ 客户端与真实端点。出站 `pong_baseband_transport_poll` 经 NAS 复用器或直接发送到 QRTR。上游会保留失败的队头，因此原生业务还需在入队前执行相同的白名单。仅靠最终发送限制不能清理已排队的非授权操作。断线应调用 `pong_baseband_transport_offline`。

本次传输层没有自动注册原生 Apple 服务，不引入上游的 PAS、硬编码地址、数据端口配置和身份合成路径。当前 Owner 使用显式业务回调。只有上层接入并验证物理 FIFO、供电、认证、SMP2P 和内存租约后，设备路径才有资格启动。离线联通不代表 CommCenter 可用、实际读卡、短码显示、IMS 注册、数据收发或呼叫成功。

## 主机复现

按 [R58 桥接复核](R58-BRIDGE.md) 取得原始版本，在项目根目录运行下列命令。最后一个参数是含两个原始 QRTR 文件的目录。

```sh
bash tools/tests/r59/test-pong-link.sh work/r58-scratch/bridge/sources/pong
```

[测试](../tools/tests/r59/test-pong-link.cpp) 使用真实协议引擎、两份生成的 C11 GLINK、两条内存 FIFO 及合成状态报文。测试和候选包使用同一份去除追踪的适配源码。ASan 与 UBSan 共通过 337 项断言。检查覆盖独占注册、重复 HELLO、冒充节点、DPM 仅发现、只读 WDA、拒绝写操作、异步反压、失配响应、RESUME、17,408 字节分片重组与擦除、断链和独立实例。未访问手机、无线网络或真实用户数据。
