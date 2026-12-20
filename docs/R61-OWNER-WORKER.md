# R61 基带串行调用与只读 UIM 查询

**R61 已将原有 C 接口串成可编译的工作流程。默认没有投递者，开机保持被动观察。** 本轮只使用主机内存和本地编译工具。没有操作手机、执行安全调用、加载基带固件、访问实体基带存储或验证真实卡状态。

## 接线与关闭条件

[生成器](../port-full74/device/scripts/plr_peripherals.py)在 PLR_MPSS_CLIENT=1 时将 [UimWorker](../port-full74/device/package/PlrMpssWorker.cpp) 编入 libPlrTouch.a。PMIC 线程只负责登记调用线程、检查待办和退出时清理。原有 auto_start=0 保留。没有启动参数、外部用户态入口、默认授权或自动重试。PLR_MPSS_CLIENT=0 仍走原被动路径。

[接口](../port-full74/device/package/PlrMpssWorker.hpp)要求在内核栈外持有一个一次性对象。本机主机编译时为 164,656 字节。日志中的 worker_bytes 是 Owner 的大小。分配 UimWorker 必须使用它本身的 sizeof。可投递的工作只有一份。

1. PMIC 线程从现有 SMEM 观测获取当前代次。availableGeneration() 只供关联，不能用作权限或 ready 证据。正常 PMIC 启动由 ace6t_pmic_power_start 的原子标记保证单实例。即使再次注册被拒或轮询失去所有者，仍继续电源轮询。注册成功后线程退出会自动停止已投递的工作。
2. 未来的可信平台调用方必须提供真实同代 DTB 与主镜像 PAS 回执、独占且排空的双环、固定映射、缓存一致性、到期时间和独立核准的 QRTR 路由。远端 SMEM 主机 1 不用于推导 QRTR 节点。调用方另须提供非阻塞的授权复核、通知与结果回调。current 必须验证来源、范围、映射属性和独占性。代码中没有这些硬件凭据的签发者。
3. 投递者只调用 post()、cancel() 和只读状态接口。投递成功后，直到 released() 返回真，调用方必须保持对象、上下文、映射及独占权有效。申请取消本身不允许解除映射。任何回调都不得释放资源、等待本线程、改动 Runtime 或直接调用传输接口。若线程停滞，必须继续隔离未释放的资源。
4. 同一 PMIC 线程消费授权、更新 Runtime、轮询 Owner、绑定 QMUX、接收状态和执行停止。接管前核对 2 MiB 窗口、AP 与 MPSS 的 0x7c000 私有区、435 入站项、478 描述符及 479、480 的各 16 KiB FIFO。当前只接受完整、未缓存的专用布局和已验证的授权。按现有 C11 对照使用 340 字节入站内容和 32 字节描述符。发现其他布局、未排空数据或任何歧义均拒绝操作。不会调用会重置游标的 GLINK 初始化函数。已排空的非零游标继续沿用。
5. 以本机单调时钟执行两侧 12 秒时效检查。没有独立线程写 Runtime。GLINK 使用独立 IPCRTR 通道，握手、服务发现、UIM 绑定都必须实际完成。QMUX 的 CTL 分配在本地处理。只有 Get Card Status 0x002f 与 Get Slot Status 0x0047 进入本次服务查询，QRTR 传输七字节 QMI SDU。传输控制消息另计。沿用既有 C 接口，Owner 为单次查询固定 UIM 采样代次，并在新建会话保留旧事务号上限。若收包阶段已出现物理槽或卡状态变化，跳过该批已失效的两条查询。普通 Owner 的排队语义保持不变。用尽后拒绝复用。
6. 两条同代同一次取样的有效答复齐全后，才向调用方交付一次状态摘要，区分物理槽、逻辑卡、PIN 与应用。槽位对应还要求明确的活动映射。Watching 表示已交付一次，不能当成实时卡状态或持续通信证明。工作线程继续观察，直到取消、到期、链路失效、UIM 通知、服务变更或重启。任何后续用途必须检查当前状态、代次和有效期。不会继续使用此前的答案。
7. 错误、重启位变化、就绪撤销、时钟失效、等待超时、租约失效、AP 侧游标被其他写入者移动等情况会终止本次工作。丢弃尚未交付的结果，解除本地绑定，不重置实体基带，不改写旧游标，不发起冷启动。发送通知前后分别核对 AP 写入的 TX head 和 RX tail。软件检查无法排除两次读取之间发生并恢复的变化，尚需真实通知、互斥、共享区回收及中断时序验证。

## 复跑与证据

完整测试依赖 [R59 固定的 Pong QRTR](R59-QRTR.md)、现有 Ace6T 与 Nuwa 源码、Xcode 命令行工具。默认只做本地主机测试。--target 加测 arm64e 对象与部分链接。--full 再用项目既有的受限链接器脚本复核基线，并在临时目录替换 libPlrTouch.a 副本里的五个成员，执行完整 XNU 重链。仅对已有本机可信构建使用这两个选项，可用 --build-root 指定已有构建目录的项目根。没有设备操作或镜像投递。

```sh
python3 -B tools/tests/r61/test-owner-worker.py --full
python3 -B tools/tests/r61/test-owner-handoff.py --local --pong work/r58-scratch/bridge/sources/pong
python3 -B tools/tests/r60/test-mpss.py --local
python3 -B tools/tests/r60/test-owner.py --legacy
```

- [双环回归](../tools/tests/r61/test-owner-worker.cpp)与[生成 PMIC 循环回归](../tools/tests/r61/test-owner-worker-pmic.inc)在 ASan 和 UBSan 下通过 84 组、11,982 项断言。52 组拒绝路径逐字节核对整块测试 SMEM 未变。其余覆盖非零游标回绕、单槽二、无卡、PIN、双卡、乱序、畸形和迟到回复、通知与重启，并验证首条 UIM 发送过程中观察到 SSR 后不会发送第二条。另测首次发送前的两类通知、门铃回调期间两个 AP 游标分别被改动。生成后的真实线程循环在合成时钟下异线程收件并持续 96 秒。
- [测试脚本](../tools/tests/r61/test-owner-worker.py)另将实际消费入口编入原 7 天时钟夹具。无人投递时仍为 14,311,404 轮、201,544 次 PMIC 发送和 62 个固定点加一次变化。注册被拒与消费上下文丢失各自验证电源循环继续。R61 原交接 18 组加 19 组、R60 原 PMIC 调度及 R58 至 R60 的 Owner、QRTR、QMUX、RMTFS 旧夹具均通过。
- 独立 arm64e iOS 18.6 编译了 Worker、客户端、Runtime、QRTR、PMIC 五个对象。基带四对象部分链接仅余 8 个标准内核导入。含五个新对象的隔离 XNU 22G100 重链未见未定义符号。将查询时间初始化后，原分支的未初始化告警已消除。编译器仍报告 Pong 转换和遮蔽、PMIC 有符号转换告警。重链仍有原构建搜索路径及两项汇编对齐告警。关闭 PLR_MPSS_CLIENT 的 PMIC 对象另经 arm64e 编译和符号核对，无 plr59 或 plr61 依赖。
- 实机仍缺真实权限来源、认证回执、SMEM 与路由所有权、可靠门铃及复位回收。测试里所有回执、时钟、共享内存、远端答复均为主机夹具。未接入存储服务、Apple 基带桥、网络注册、数据、IMS 或语音。完整重链无法替代最终实包核对与对应编号的实机验收。
