# R60 单一 MPSS 通道的事务、流控和换卡回归

这轮只验证主机上的协议实现。测试使用两个内存 FIFO、实际生成的 GLINK 和固定的 Pong QRTR 引擎。所有设备端回复、授权回执和时钟均为测试输入。生产观察器保持 `auto_start=0`。R59 没有运行活跃 Owner，因此这些问题不能解释当时的实机重启，也不能用于判定 MPSS 是否运行。

## 第二轮审查复核

| 项目 | 修改前在内存对端复现 | 修改后使用同组输入 |
| --- | --- | --- |
| R2-02 | 四种查询先收到外层完整、内部错误的回复，随后同事务正确回复均超时 | UIM Card、UIM Slot、DMS Device、NAS Serving 均只交付一次 Answer |
| R2-03 | UIM 排在首位且十次发送无响应，25 次轮询后 NAS、DMS 均未发出 | 两种入队顺序均发出 NAS、DMS，UIM 保持 Queued，收到有效 RESUME 后发送 |
| R2-04 | 十次查询都在超时后收到完整匹配回复，第十一次仍排队 | 第十一次已发送，旧请求没有获得答案。完全静默的对照仍在排队 |
| R2-06 | 仅撤销并恢复 UIM 就丢失 NAS 完成事件，立即重绑失败 | NAS 仍可取到 Answer。立即重绑成功，旧 UIM 请求只返回一次 Failure |
| R2-07 | 槽位通知显示两个槽均无卡，旧 Card 回复仍报告逻辑 ready | 物理 absent 位图保留为 3，逻辑 ready 为 0，旧主机请求得到 Indication |

## 处理规则

- [传输层](../port-full74/device/package/PlrMpssPong.hpp)把应用事务与 QRTR 物理收据分开。上层接受后才清除对应应用槽，并再次检查链路代次和事务。匹配的 QMI 外层回复可证明对端消费过请求，每份收据只归还一次额度。内部解析失败时应用仍可等待同事务的正确回复。超时或热插拔只撤销应用等待。发送前检查 256 槽收据表的空间及未结清的同一事务，满表返回 EAGAIN。真实 RESUME 清理对应流的旧收据，端点撤销或断链清理所属状态。静默超时不归还额度。
- [Owner](../port-full74/device/package/PlrMpssOwner.hpp)在一轮中最多尝试四个查询。暂时受阻时跳过同一远端节点和端口，其余端点按原事务顺序继续。Card、Slot 共享 UIM 端点，不能互相超车。没有修改十次在途额度上限，也没有添加定时放行。
- [共享查询状态](../port-full74/device/package/PlrMpssLink.hpp)与 [QMUX](../port-full74/device/package/PlrMpssQmux.hpp)分别记录链路会话和 UIM、DMS、NAS 路由代次。撤销后即使同号端口重新出现，旧 CID 也不再有效。重绑或分配新 CID 时回收失效客户端，保留挂起请求供主机调用 `take` 取得一次 Failure。同类请求在该完成事件取走前返回 Busy。无路由变化的重复绑定仍返回 false。整条链路丢失则丢弃旧会话，不跨会话转交结果。主机流内 CID 不复用，Owner 发出的 QMI 查询事务号也不绕回。
- [UIM 解析](../port-full74/device/package/PlrMpssProtocol.hpp)完整验证通知后才推进采样代次。任一 Card 或 Slot 通知都会使此前已发送的两类请求和未取走的旧答案失效。尚未发送的请求保留排队顺序，实际发送时使用新代次。通知仅发布自身维度，主机需重新查询另一维度。收到互相矛盾的两份查询回复时清空本轮快照，仍待取的结果报告 Failure，需重查。没有自动发起新查询。

`Cards.ready` 表示逻辑 SIM 或 USIM 应用就绪。`State::mappedReady()` 返回物理卡槽位图，要求卡槽有卡、激活、明确映射到同轮已就绪的逻辑应用。仅物理槽二插卡且映射到逻辑槽一时，逻辑位图为 1，物理位图为 2。未知映射不推断槽位。该检查无法证明网络注册、IMS、数据通路、通话或 Apple 界面状态。线上协议不会携带本地代次，仍须由单一所有者在断链时排空旧队列，避免复用旧事务。

## 主机复跑

在 macOS 项目根目录运行。需 Xcode 命令行工具、板级 GLINK 来源及 [R59 使用的固定 Pong 文件](R59-QRTR.md)。[GLINK 生成脚本](../port-full74/device/scripts/plr_mpss_link.py)从 `work/board/pinned/UniXNU-ace6t-ios27/board/package/Adsp` 读取 `QcomGlink.c` 和 `.h`。默认在 `work/r58-scratch/bridge/sources/pong` 找 `PongModemQrtr.cpp` 和 `.h`，可用 `--pong` 指定已有目录。[适配脚本](../port-full74/device/scripts/plr_mpss_pong.py)校验原件摘要。测试不下载文件，不依赖原厂卡数据，不调用设备工具。

```sh
python3 -B tools/tests/r60/test-owner.py
python3 -B tools/tests/r60/test-owner.py --legacy
```

[入口](../tools/tests/r60/test-owner.py)在临时目录提取 R59 测试助手，编译时启用 ASan 和 UBSan。只有 RMTFS 夹具调整测试对端的挂载条件和公告消费，不替换 Owner 的实现。此轮主机结果如下。

| 用例 | 断言 | 增补覆盖 |
| --- | ---: | --- |
| [Owner / QMUX](../tools/tests/r60/test-owner.cpp) | 10,024 | 同号端口删除和恢复、先重绑或先取结果、12 个客户端占满、未发送撤销、两类热插拔、仅卡槽二、双卡反向映射 |
| [Pong 收据](../tools/tests/r60/test-owner-flow.cpp) | 2,292 | 26 个模拟端点填满 256 份收据、重复回复、错误消息或端点、RESUME 前后隔离、回调中撤销端点和断链 |
| [RMTFS 双环](../tools/tests/r60/test-rmtfs-owner.cpp) | 5,084 | 两个合成卷、四批交错读取、逆序消费及重叠窗口拒绝 |

`--legacy` 同时运行 R58 协议、Link、QMUX 和 R59 Owner、Pong 五组原测试。本次依次通过 324,885、318、263,494、274、337 项断言。主机上的 State 为 168 字节，QMUX 为 312 字节。主机断言只说明这些路径在合成输入下的行为，实包和实机需要按各自镜像另验。基带启动前提与同轮只读取样见 [R60 MPSS](R60-MPSS.md)。
