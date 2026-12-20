# PLR110 R59 基带只读文件服务

**C11 的六个文件已在电脑内存中的 QRTR 与 GLINK 链路逐字节核对通过。** 其中五个是 [R58 MCFG 白名单](R58-MCFG.md) 中的配置和索引，另一个是原厂基带设备树直接指定的 OEM 子进程映像。第六个文件必须单独绑定，默认关闭。尚无 PLR110 实机 RRQ、传输完成或子进程启动的证据，读卡、联网及呼叫均待验证。

## 原厂文件依据

[离线检查器](../tools/tests/r59/tftp-c11.py) 使用 [C11 分区校验](../tools/plr_c11_memory.py) 读取原厂完整 OTA，在内存中核对操作、分区、两份 FAT、文件长度与摘要。解析 `modem_dtb.b01` 中两个 FDT，首个长 79,216 字节，第二个长 5,216 字节。仅首个树包含下表的属性。

| 证据 | 值 |
|---|---|
| `modem_dtb.b01` 的 SHA-256 | `345da48ccd1e21e19660ed034a377cd951660c95c710c576e2bdc8009b462ecf` |
| 节点 | `/sw/core/debugtools/pd_mon/oem_process` |
| `pd_binary_remote_path` | `/rfs/readonly/firmware/image/modem_oem/qdsp6_oemsw.mbn` |
| 对应 FAT 文件 | `/image/modem_oem/qdsp6_oemsw.mbn` |
| OEM 文件长度与格式 | 22,052,248 字节，ELF32 小端 |
| OEM 文件 SHA-256 | `af36342ddec314e091f5040e1d432dc2cff5d313ec5b4e6985db641c2d773a0c` |

设备树中的路径包含 `/rfs`。参考 [Pong 的路径映射](https://github.com/Chengdong-Yu/pong-baseband/blob/817a2854bec6dad7a70ad6456dac1ad3274ca345/PongModemFiles.h#L70-L84)，TFTP 客户端也可能仅传 `/readonly/firmware/image/modem_oem/qdsp6_oemsw.mbn`。仅针对这同一份 OEM 文件逐字匹配上述两种写法。禁止全局剥离前缀、大小写折叠、目录遍历、动态打开路径或回退到其他文件。静态属性无法证明 PLR110 一定经 TFTP 请求映像，也无法确定线上保留哪个前缀。

[Fuxi 实机版说明](https://github.com/ljhhkx529/unixnu-fuxi/blob/0645bfd3da2725fe734d49577645f67f049fd1c5/package/FuxiModemTftp.h#L37-L45) 记录该机型会写后回读 `/readwrite/mcfg.tmp` 和写入 `/readwrite/server_check.txt`，其[实现](https://github.com/ljhhkx529/unixnu-fuxi/blob/0645bfd3da2725fe734d49577645f67f049fd1c5/package/FuxiModemTftp.cpp#L151-L187) 使用会话内存。[Pong](https://github.com/Chengdong-Yu/pong-baseband/blob/817a2854bec6dad7a70ad6456dac1ad3274ca345/PongModemFiles.h#L168-L224) 有通用写入回调，不能据此认定 PLR110 也需要这两个文件。C11 modem FAT 的 ASCII 搜索中，`mcfg.tmp` 为零处，`/readwrite/server_check.txt` 的五处分别属于 `wcn7750/wpss.b06`、`adsp.b09`、`adsp.b17`、`adsp.b37` 和 `cdsp.b05`。静态搜索无法排除压缩或运行时拼接路径。两个路径的读写请求在当前实现里一律拒绝，没有新增 RAM 写入服务，也不触碰 NV。

## 服务约束与集成

- [PlrMpssTftp.hpp](../port-full74/device/package/PlrMpssTftp.hpp) 复用 [PlrMcfgReadOnly.hpp](../port-full74/device/package/PlrMcfgReadOnly.hpp) 的原五项策略和协商解析。`bind` 或 `bindPacked` 必须先验证全部五个文件。后者固定按 `kFiles` 顺序接收 309,991 字节，任何额外字节都会拒绝。可选 `bindOem(data, size)` 仅在成功绑定目录后、启动服务前接受一次，校验文件长度、指针区间和完整 SHA-256。OEM 映像只在绑定时散列，调用方须保证映射在 `unbind` 前只读、驻留且不被替换。
- [Owner](../port-full74/device/package/PlrMpssOwner.hpp) 可在 `attach` 前调用 `bindCatalog` 和可选 `bindOem`。实际交付固件映射仍需另行实现。本测试没有打包固件，也没有更改启动顺序。
- [Pong 注册逻辑](https://github.com/Chengdong-Yu/pong-baseband/blob/817a2854bec6dad7a70ad6456dac1ad3274ca345/PongModemFiles.h#L33-L40) 和 [tqftpserv](https://github.com/linux-msm/tqftpserv/blob/master/tqftpserv.c#L965) 使用 QRTR 服务 `0x1000` 和版本 1。[Fuxi 的协议常量](https://github.com/ljhhkx529/QcomBaseband/blob/919ac5df06e4b7ac921d0f834c1a0853b2b160c7/drivers/QcomBaseband/platform/fuxi/fuxi_tftp.h#L57-L72) 给出可选版本 3 及本地端口规划。`start(wire, peer)` 仅发布版本 1 到 `0x4003`。额外显式传 `true` 才同时在 `0x4004` 发布版本 3。实例号均为 0，版本占实例字低八位。`0x4010` 至 `0x4013` 为四个并发传输端口。该端口规划属于本地主机选择。
- 单线程拥有通道。`Tftp::receive` 只解析并入队，`poll(wire, nowMs)` 在传输层轮询完成后发送。每次同步发送时 `allow` 限一次，必须匹配服务号、两端口、对端节点和全部载荷。`DEL_CLIENT` 触发 `remove(port)` 清理队列与传输，断链触发 `offline` 清除活动状态和报文缓冲。`unbind` 再清除目录和 OEM 指针。状态占 5,040 字节，预分配于内核栈外。输入队列最多 12 项，只保存元数据，最多保留一条待发错误。
- 按 [RFC 1350](https://www.rfc-editor.org/rfc/rfc1350)、[2347](https://www.rfc-editor.org/rfc/rfc2347)、[2348](https://www.rfc-editor.org/rfc/rfc2348) 和 [2349](https://www.rfc-editor.org/rfc/rfc2349) 的只读子集处理 RRQ、OACK、ACK0、DATA、ACK 和 ERROR。仅接受 octet 模式。选项限 `blksize`、`tsize`、`seek`、`rsize`、`wsize` 和 `timeoutms`，后四者来自社区协议实现。默认 512 字节，协商块长上限 4,000 字节，窗口固定一块，`tsize` 返回全文件长度。错误码 1、2、4、5、8 分别覆盖未知文件、写请求或文件校验失败、非法操作、传输 ID 不符、协商或区间错误。没有模拟成功响应。
- 每块含首发最多五次，等待时间默认 1,000 毫秒。`EAGAIN` 不消耗已发送次数，长时间没有进展也会超时关闭。只在确认已成功发送的当前块时推进读取位置。文件长度为块长整数倍时必须额外发送零长度 DATA。拒绝 `floor(请求字节数 / 块长) + 1 > 65535` 的请求，禁止块号回绕到 ACK0。完整 OEM 文件用 512 字节需 43,071 块，用 4,000 字节需 5,514 块，最小可用块长为 337 字节。仍可用 8 字节小块读取短区间。

## 可复核测试

在仓库根目录运行。公开测试需要 Clang、C++17、ASan、UBSan 及 CommonCrypto 或 OpenSSL。`--ota` 另需本地 `packages/PLR110_17.0.1.200_CN01_C11.zip`、`work/update_metadata_pb2.py` 和 protobuf。测试只经匿名管道传入文件内容。`--oem` 另用匿名内存映射，校验错误样本后将映射切换为只读。`--pong` 需要本地固定版 [Pong 源码](https://github.com/Chengdong-Yu/pong-baseband/tree/817a2854bec6dad7a70ad6456dac1ad3274ca345) 目录和 [GLINK 源码](../port-full74/device/scripts/plr_mpss_link.py) 所指定的本地依赖，缺少时不能复核这一层。

```sh
python3 -B tools/check-plr-tftp.py
work/venv/bin/python -B tools/check-plr-tftp.py --ota
work/venv/bin/python -B tools/check-plr-tftp.py --ota --oem
work/venv/bin/python -B tools/check-plr-tftp.py --ota --oem --pong work/r58-scratch/bridge/sources/pong
```

| 运行选项 | 本次离线结果 |
|---|---|
| 无 | 524 项断言，检查未绑定、错误数据与拒绝发布 |
| `--ota` | 250,287 项断言，21 次直接回读核对 719,075 字节 |
| `--ota --pong` 加源码目录 | 251,597 项断言，另有 5 文件 309,991 字节通过 GLINK 双向内存环，17 次 RESUME |
| `--ota --oem` | 4,663,395 项断言，27 次直接回读核对 67,924,371 字节。OEM 传输 245,093 个 DATA 帧，注入 236 次反压 |
| `--ota --oem --pong` 加源码目录 | 4,740,841 项断言，另有 6 文件 22,362,239 字节通过 GLINK 双向内存环，5,601 次回包授权、1,119 次 RESUME、8 次 QRTR 反压 |

[回归入口](../tools/check-plr-tftp.py) 使用 [C++ 回调测试](../tools/tests/r59/test-tftp.cpp) 和 [Pong 集成测试](../tools/tests/r59/tftp-pong.hpp)。直接回读包含重复全文件、切片与边界用例，不能将总字节数解释成固件大小。两项末块用例分别在第 65,535 块收到短数据和空数据，超过该上限的请求在传输前被拒绝。集成测试通过[摘要锁定与适配脚本](../port-full74/device/scripts/plr_mpss_pong.py) 编译 Pong QRTR，暂缓模拟对端的 RESUME，耗尽真实 QRTR 发送额度后恢复，核实无重复计入或跳过的数据。时间、节点号及接收端均由主机测试提供，无法据此推算真实吞吐、时序或调制解调器上线情况。

实机验证仍需先取得板级启动、固件认证、真实对端 HELLO 和服务发现的证据，再观察是否有命中白名单的 RRQ、有效 ACK、完整结束以及 OEM 子进程上线。记录只应保留分类计数，避免收集任意请求路径、文件内容及用户标识。
