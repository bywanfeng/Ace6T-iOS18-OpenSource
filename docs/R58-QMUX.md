# R58 QMUX 只读请求与事务测试

`PlrMpssQmux.hpp` 在内存里解一帧完整 QMUX 请求，CTL 仅处理本地分配与释放。业务请求经过固定白名单转换成 `Link::request`。Link 重新构造无参数 QRTR 查询，接收端只给可信调用方返回分类结果。本模块没有文件、设备、日志、堆分配或原始包转发接口。

## 协议范围

| 服务 | 允许的消息 | 返回值 |
| --- | --- | --- |
| [CTL](https://github.com/linux-mobile-broadband/libqmi/blob/main/data/qmi-service-ctl.json) 0 | 0x22、0x23 | 本地 24 字节成功答复或 19 字节错误答复 |
| [UIM](https://github.com/linux-mobile-broadband/libqmi/blob/main/data/qmi-service-uim.json) 11 | 0x2f、0x47 | 逻辑卡和物理槽分别返回已有的状态掩码 |
| [NAS](https://github.com/linux-mobile-broadband/libqmi/blob/main/data/qmi-service-nas.json) 3 | 0x24 | 注册、CS 与 PS 附着类别 |
| [DMS](https://github.com/linux-mobile-broadband/libqmi/blob/main/data/qmi-service-dms.json) 2 | 0x25 | 仅 Link 对 0x11 字段存在性的布尔判断，不推断内容有效性 |

帧头和 CTL 行为对照 [Trogdor coachz_bb_qmux.h 固定版本](https://github.com/chiba233/Trogdor-ipadOS/blob/58b5bc8bfc04482014ff403078435e581e58a5b0/platform/coachz-prelink/pending/baseband/coachz_bb_qmux.h)。私有服务、设置、PIN、激活、槽位切换、拨号、透传、额外 TLV、复合消息、非请求帧都不会进入发送队列。仅 `Disposition::Control` 产生字节回复。其他错误无回复，调用者需处理返回值。

## 调用约定

1. 单一串行所有者维护一个已完成 HELLO 的 Link，调用 `Qmux::bind(link)`。Link 必须活得更久。预先公告的远端服务与本地节点、端口、代次必须一致。一次最多 12 个本地客户端、4 个逻辑输入通道。
2. `submit(channel, bytes, length, timeoutMs, reply)` 同步消费一帧，输入与输出分离。CTL 请求按有序、恰好一次递交，调用方负责传输重放处理。业务超时范围取 1 到 30000 毫秒。同一客户端的未收取事务号不能复用，同一类查询全局最多一个。不同客户端可同时使用相同的主机事务号。Link 在单一本地端口上分配严格递增的 16 位事务号。
3. 驱动 Link 的 poll，调用 `take(kind, completion)` 取一次结果，按 channel、service、cid、transaction 分发。仅 Answer 的业务字段有效。Indication、Timeout 和 Failure 不带业务载荷。存在未收取请求时拒绝释放。CID 在本对象内只增不复用，累计 254 次分配后拒绝继续。事务号耗尽需换新 Link 与新端口。
4. 断链、代次变化会丢弃本地关联。上层还应在 SSR、主机换流、服务删除时主动 detach 并排空队列，尤其是相同 NAS 或 DMS 端点删除后在两次调用间按原址重建的情况。detach 不撤销 Link 中已经排队的操作。新建 Qmux 之前必须保证旧输入已清空。

## 复测与边界

运行 `bash tools/tests/r58/test-qmux.sh`。脚本使用工作树的 GLINK 暂存脚本和内存夹具。使用 ASan、UBSan 实跑双 RAM FIFO，263494 次断言通过，10 条只读查询到达模拟对端，Qmux 占 256 字节。测试覆盖全部 256 个 CTL 分配服务值、四个服务的全消息号空间、异常长度、跨通道与事务冲突、错端点、通知早于发包和等待时到达、超时、失败、重启与限额。DMS 无字段分支经内存链路，字段存在的正例仅注入布尔分类。另用本机 22G100 的 PlrMotion 编译参数对 bind、submit、take 包装函数执行 arm64e 编译，开启 256 字节栈帧警告与 Werror，生成 Mach-O 对象。

当前多个客户端共用 Link 的单个本地 QRTR 端口，未实现每个 CID 独立 QRTR 端口与 DEL_CLIENT。未对接 AppleBasebandManager、CommCenter 或用户客户端，未生成 UIM、NAS、DMS 原始业务回复，未支持 CTL 版本枚举、同步或 Apple 私有握手。没有实机、蜂窝接入、读卡、号码显示或通话成功证据。
