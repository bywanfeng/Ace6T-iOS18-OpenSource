# R58 MPSS 只读协议回归

[解析器](../port-full74/device/package/PlrMpssProtocol.hpp) 只处理独立 MPSS 链路交给它的完整 QRTR v1 数据报。没有发包、卡操作、设备访问、等待、分配或日志。测试用合成数据，没有设备证据。是否已启动基带、能否收发 UIM、系统能否识别 SIM 和注册网络，仍需分层验证。

## 接入

- 单一串行调用方持有 `plrmpss::State s{}`。启动、断链和子系统重启时执行 `reset(s, localNode, localPort)`，清空传输队列。本地客户端端口未确定时传 0，只观察服务。QRTR 节点号要来自链路，不能从 SMEM PID 推断。
- 用单调毫秒时钟调用 `feed(s, frame, bytes, nowMs)` 和 `tick(s, nowMs)`。延迟投递的帧应传入第五个参数，即接收时的 `s.generation`。报文最大 4128 字节，含 32 字节头，支持完整净载荷或按 4 字节对齐。调用方负责 GLINK 分片重组和流控。
- 只有直接对端的 HELLO 与 UIM 服务声明均到齐后，`s.uim.port` 才非零。服务早于 HELLO 时，后者会返回 `Event::Hello` 并完成选择。仅保留最多 4 个 UIM 实例，无关服务不占位。换端点、删除、BYE、EXIT 和重置均撤销旧观察值与请求。重复 HELLO 不能证明发生过重启。
- 只为真实观测到的查询登记 `expect(s, msg, tx, nowMs, timeoutMs)`。允许 0x002f 和 0x0047 各有一个未决请求，响应可逆序返回。事务号在同一本地端口严格递增，不能复用，回绕前换新端口。代次只在本地可见，端点和事务号同时复用将无法区分迟到的线上响应。无请求时仅接受匹配端点的 0x0032 和 0x0048 状态通知。新的同类通知撤销旧请求。
- 长度、结果和状态 TLV、嵌套数组逐层校验，成功后才更新快照。可选未知 TLV 只检查外层边界。状态数组各限 8 项，每卡最多 8 个应用，应用标识字段上限 32 字节。这些是本解析器的限额。跳过 AID、ICCID 和扩展字段，不保留原始内容。只记录事件类别和必要的汇总位图。

## 解读

`count == 0` 表示没有有效观察值。所有位图的 bit 0 对应第一项，bit 1 对应第二项。逻辑卡和物理槽独立更新，不假设索引相同。

| 查询 | 结果 |
| --- | --- |
| 0x002f Get Card Status | `cards` 中的 present、absent、error 表示逻辑卡状态。apps 表示有应用，pin 和 blocked 分开标识需 PIN 和需 PUK 或已阻止。ready 只计 SIM/USIM 的应用就绪且没有 PIN 阻塞。同一卡有多个应用时各位图可重叠。 |
| 0x0047 Get Slot Status | `slots` 中的 present、absent、unknown 表示物理卡状态。active 和 logical 表示激活及其逻辑映射，logical 以 1 起算，0 表示未知或未激活。仅第二槽插卡时 present 应为 2，即使它映射到逻辑卡 1。 |

超时、失败、截断和无服务都不能据此判定无卡。应用就绪也不能证明网络或通话可用。字段定义见 [libqmi UIM 消息](https://github.com/linux-mobile-broadband/libqmi/blob/main/data/qmi-service-uim.json) 和 [枚举](https://github.com/linux-mobile-broadband/libqmi/blob/main/src/libqmi-glib/qmi-enums-uim.h)。传输格式对照 [Linux QRTR](https://github.com/torvalds/linux/blob/master/net/qrtr/af_qrtr.c) 和 [Nuwa 3a90d55](https://github.com/pubglite55/UniXNU-nuwa/blob/3a90d559b9b390a7382b094af158eec246d3623c/package/QcomQrtr.c)，槽位布局交叉核对 [Coachz 58b5bc8](https://github.com/chiba233/Trogdor-ipadOS/blob/58b5bc8bfc04482014ff403078435e581e58a5b0/platform/coachz-prelink/pending/baseband/coachz_bb_esim.h)。

## 主机验证

从项目根目录运行 [内存测试](../tools/tests/r58/test-mpss.cpp)。

```sh
out="$(mktemp -d)"
xcrun clang++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fno-rtti -fno-exceptions \
  -fsanitize=address,undefined -fno-sanitize-recover=all -Iport-full74/device/package \
  tools/tests/r58/test-mpss.cpp -o "$out/test-mpss"
"$out/test-mpss"
```

ASan/UBSan 和独立的 `-Os` 编译均通过 324885 个断言，含逐字节变异、逐长度截断、乱序、迟到 HELLO、第 33 项服务、端点更换、重启、双卡、仅槽 2、空槽、PIN 与错误。状态占用 160 字节。另以 22G100 PlrMotion.cpp 的编译记录对调用全部 API 的临时包装单元执行 `-mgeneral-regs-only -Werror -Wframe-larger-than=256`，生成 arm64e、最低版本 18.6 的 Mach-O 对象，未解析符号仅有两个编译器栈保护符号。这是独立对象编译验证，整包接线与实机结果需另行核对。
