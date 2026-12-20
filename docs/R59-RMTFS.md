# R59 RMTFS 请求、应答与暂存区

[QMI 解码](../port-full74/device/package/PlrRmtfsQmi.hpp) 与 [QRTR 适配器](../port-full74/device/package/PlrRmtfsQrtr.hpp) 将经授权的 RMTFS 请求接到 [R58 RAM 写时复制层](R58-RMTFS-RAM.md)。本轮仅使用进程内生成的字节、双 RAM 队列和模拟对端。未连接手机、读取 NV 或备份、映射物理地址、配置权限或修改原始分区。

## 协议与边界

参考 linux-msm 的 [QMI 消息定义](https://github.com/linux-msm/rmtfs/blob/master/qmi_rmtfs.h)、[TLV 定义](https://github.com/linux-msm/rmtfs/blob/master/qmi_rmtfs.c)、[请求处理](https://github.com/linux-msm/rmtfs/blob/master/rmtfs.c) 和 [共享窗口检查](https://github.com/linux-msm/rmtfs/blob/master/sharedmem.c#L303-L333)。服务 14 的打包实例字段为 1，本地端口 0x102 与 [Pong 注册代码](https://github.com/Chengdong-Yu/pong-baseband/blob/817a2854bec6dad7a70ad6456dac1ad3274ca345/PongModemRuntime.cpp#L346) 一致。[Pong 的设备实现](https://github.com/Chengdong-Yu/pong-baseband/blob/817a2854bec6dad7a70ad6456dac1ad3274ca345/PongModemRmtfs.h) 仅作格式对照。共享区大小取自 [PLR110 板级记录](R57-CELLULAR.md)，不沿用 Pong 的物理布局、文件后端或缓存操作。

| 请求 | 处理与限制 |
| --- | --- |
| 1 OPEN | 只接受显式提供的白名单卷，线端最多一个尾 NUL，去除后按精确长度匹配。同一节点与源端口重复打开共用 caller。 |
| 2 CLOSE | 使所有该 caller 的副本失效，撤销其窗口限额。重新打开须重新申请，并能读到本代 RAM 写入。 |
| 3 RW_IOVEC | 方向 0 读入共享区，1 写入 RAM 覆盖层。一次最多 32 个向量，合计最多 128 个 512 字节扇区。强制同步标志置 1 时整批失败，不确认持久化。 |
| 4 ALLOC_BUFF | 已验证窗口内申请非零范围，返回 64 位总线地址。每个 caller 必须单独申请，共用同一节点的窗口基址，各自按最近一次成功申请的长度检查。 |
| 5 GET_DEV_ERROR | 返回该 caller 最近一次完成解码的 I/O 是否失败，仅表示本内存服务的 0 或 1。没有探测物理介质健康。 |

QMI 只接受一条完整请求，结果 TLV 2 的长度为 4。失败时不附加扩展字段。服务端丢弃截断头、外层长度不符、越权节点、旧代次、内部别名和回复缓冲不足的输入。其余已分发但不支持、未绑定到具体卷、字段重复、向量越界或额度不足的请求返回失败。未绑定服务没有可供公告的端点。

## 所有权与接入

1. 单一所有者在栈外零初始化 `plrrmtfs::Store`、`QmiServer`、`QrtrService<plrmpss::PongTransport>`。先按 R58 契约 start 和 provide，整个服务期间独占 Store。地址来源、卷标签和活动槽必须从可信板级信息独立核验。没有自动探查或槽位回退。
2. `server.bind(store, Lease{mapped,bus,bytes,node,store.generation,permissions})` 借用已经映射、清零、完成权限交接且对双方可见的动态 4 MiB 窗口。bus 非零，至少 4 KiB 对齐，末字节不超过 32 位范围。总线地址仅用于减法和构造回复，绝不转为指针。每个向量检查地址下界、扇区对齐和剩余容量，再由 Store 一次性预检所有媒体范围、重叠和限额。
3. 权限必须显式包括 `Dedicated | SharedWithPeer | Coherent | Sanitized`，并至少选择一个方向。`ServeRead` 表示 CPU 可写、对端可读。`ServeWrite` 表示 CPU 可读、对端可写，且写入仅限 RAM。标志由上层提供，解码器无法替代实际授权、缓存一致性或所有权核验。非一致、未清零或所有权不确定时不得启用。
4. 链路完成 HELLO 后调用 `svc.attach(owner,server,owner.generation)`，每轮先由唯一所有者调用 `owner.poll()`，随后调用 `svc.poll(owner.generation)`。注册成功仅表示已交给 QRTR，实际公告须由后续传输完成。端口 0x102 的同步 RX 交给 `svc.receive(owner.generation,local,node,port,data,n)`。若上层存在异步队列，必须另外丢弃旧代次帧。
5. 将实际 TX 检查路由到 `svc.allow(service,local,node,port,data,n)`。仅在 send 调用栈内允许队首回复按端点和字节逐项匹配一次。最多缓存 8 个已编码回复，队列满时不执行新请求。EAGAIN 重发已编码结果，避免重复执行存储操作。相同端口重复的在途事务号不会再次执行。请求一旦回复完成，重放抑制由上层承担。
6. 在 `PongHooks::clientGone` 中调用 `svc.remove(port)`，撤销该端口的句柄和限额，移除待发回复，保留本代覆盖。正常退役调用 `svc.retire(owner.generation)`，遇到 EAGAIN 继续调用。断链或 SSR 调用 `svc.shutdown()` 并撤销传输登记。代次不符及不可重试错误也会停止转发、擦除写过的 RAM 扇区并释放逻辑绑定。外部共享窗口交还前必须由其所有者安全撤权并擦除。模块不会触碰所有权不确定的窗口。

## 独立复测

```sh
bash tools/tests/r59/test-rmtfs-qmi.sh
bash tools/tests/r59/test-rmtfs-pong.sh
```

第二条脚本使用工作树中的固定哈希 GLINK 和 Pong QRTR 暂存脚本。默认取 `work/r58-scratch/bridge/sources/pong`，也可将其他本地 Pong 源目录作为首个参数。主机测试只替换了内核日志与时间函数。两项均启用 ASan、UBSan、Werror。

- 直接服务回归通过 1033 项断言，44 次 RAM 回包，覆盖权限、缺失绑定、异常字段、端口隔离、越界、限额、写后读、原本不变、回压、断链和代次。QmiServer 占 632 字节，适配器占 328 字节。
- 双 RAM FIFO 经过 C11 GLINK、Pong QRTR、RMTFS QMI 与 R58 Store，199 项断言通过，9 次 QMI 回包。验证 OPEN、ALLOC、读写、强制同步失败、错误分类、客户端离开、重新打开和 BYE 回收。
- 使用本机 22G100 PlrMotion 编译记录与实际 PongTransport 模板实例，另行编译 bind、attach、receive、poll、retire、allow 和 remove，生成 arm64e Mach-O 对象，启用 256 字节栈帧警告与 Werror。独立对象编译没有验证设备运行或真实链接生命周期。

实际设备仍缺少经过核验的原始只读来源、共享区分配和授权证据，以及缓存与故障回收验证。强制同步被拒绝、每个 caller 需独立申请窗口、512 字节地址对齐及 128 KiB 总覆盖额度均可能限制实际固件兼容性。模拟链路通过不能据此判断读卡、网络注册或拨号已经恢复。
