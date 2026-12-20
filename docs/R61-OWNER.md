# R61 识卡查询的状态交接

**R60 的主机接口可能在基带已失效时交付先前的查卡结果。** R61 在取结果、绑定和排队时复查链路代次与时间。R60 实包的生产观察器仍为 `auto_start=0`，没有证据表明手机实际进入这段流程。

## 复现和修正

内存对端先交付一份有效的模拟 Card 回复，主机暂不取结果。保持 Owner 暂停，让实际生成的 PMIC 观察函数先读取更新后的模拟入站项 435。在旧版中，Runtime 已经失效，QMUX 仍可从缓存状态取出旧 Answer 并接受新请求。对照结果来自 ASan 和 UBSan 主机测试。

| 两次 Owner 轮询间的变化 | R60 | R61 |
| --- | --- | --- |
| fatal、重启位翻转、ready 消失、stop-ack、shutdown-ack、入站缺失或无效 | 7 组均交付旧状态并接受排队 | 7 组均拒绝，输出清空 |
| 同一毫秒出现新代次及模拟认证回执 | 新代次 ready 时仍可取旧答案 | 旧 Owner 失效，新代次保持有效 |
| 时钟倒退、满 12 秒未更新、仅 PMIC 继续更新而 Owner 停滞 | 均能取到旧答案 | 均拒绝。11,999 毫秒的有效对照仍可用 |
| 心跳比 Owner 晚 1 秒，随后提交 100 毫秒的查询 | 直接请求误拒绝，QMUX 可入队却立即超时 | 正常入队，以接收请求时刻计时 |
| 过期或未来时间申请绑定，或用过期时刻再轮询 | 旧时间可以让请求进入等待回复状态 | 在进入 GLINK 前拒绝 |

[Owner](../port-full74/device/package/PlrMpssOwner.hpp)把时钟和校验回调绑定到[共享查询状态](../port-full74/device/package/PlrMpssLink.hpp)。[QMUX](../port-full74/device/package/PlrMpssQmux.hpp)在绑定、提交和取结果时重新检查启动代次、QRTR 会话、链路状态及时间。Runtime 观察和 Owner 轮询各自适用原有 12 秒上限。任意一方停滞都不能由另一方的活动续期。主机失效会解除过期绑定，重新绑定需分配新 CID。C 接口签名不变，[客户端](../port-full74/device/package/PlrMpssClient.cpp)使用 [Runtime](../port-full74/device/package/PlrModemRuntime.cpp) 的单调时钟。C++ 直接接入必须显式提供时钟。

## 复跑

在仓库根目录执行。默认只需 Python 3、Clang 和仓库源码。它提取实际校验函数、查询状态和 QMUX，用合成链路状态覆盖 18 种情形、329 项断言。

```sh
python3 -B tools/tests/r61/test-owner-handoff.py
```

本地完整回归还需 [R59 固定 Pong 源码](R59-QRTR.md)、板级 GLINK 及 [PLR 外设生成器](../port-full74/device/scripts/plr_peripherals.py)正常使用的板级和 Nuwa 源码。令 `PLR_PONG_DIR` 指向含原始 `PongModemQrtr.cpp` 和 `.h` 的目录，也可用 `--pong` 指定。生成和编译仅写临时目录。19 组附加用例使用真实 C 入口、生成后的 PMIC 观察函数、内存 FIFO 和现有 QRTR 实现。仅在另一个保留原始六份输入的 R60 源码副本中，可追加 `--r60-baseline` 重现旧行为。该模式核对摘要并单独标明复现结果。

```sh
python3 -B tools/tests/r61/test-owner-handoff.py --local
```

## 实机边界

R61 的 [PMIC 线程](../port-full74/device/scripts/plr_peripherals.py)已增加[串行消费者](R61-OWNER-WORKER.md)，具备在授权交接后调用 attach、poll 和查询接口的代码。它不签发交接。没有真实的认证回执来源、独占 FIFO 授权或触发投递的代码，启动后继续被动观察。交接测试依赖同一个串行所有者，不能允许多个线程并发写入 Runtime。没有执行设备操作、SCM 调用或真实 QMI。识卡、驻网和通话仍须独立验收。
