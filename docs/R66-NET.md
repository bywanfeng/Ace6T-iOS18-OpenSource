# R66 07 Wi‑Fi 数据面

**已改待实机**。本项基于 R65 和 R66 两版实际生成的驱动，使用主机夹具做对照和边界回归。外网、扫描稳定和关开重连均**未验证**。未操作设备，未调用真实网络接口。整包核验见 [R66 结果](R66-RESULTS.md)。

## 变更和对照

R65 对照生成文件与 160eee43b59a87e4 的构建记录相符。真实生成的 C++ 工作者、环、收包及缓存函数使用内存里的寄存器、描述符、mbuf、时间与拷贝夹具。以下均为 ASan 与 UBSan 主机回放。

| 相同输入 | R65 | R66 |
|---|---|---|
| 连接循环加扫描内回调，31 条 CE1 指示，末条为匹配 peer map | 归还 0，映射未更新 | 归还 31，末条更新，CE2 两份 WMI 额度保留 |
| 切换 A→B，首个 B 映射尚未收到 | 首个描述符携带 A 索引 | 首个描述符恢复原驱动初值，两版发送头都前进 8，后续 B 索引生效 |
| 重连首个 DMA 忙，其余有空槽 | 未发送 | 另取可用缓冲，M4 cookie 对应真实槽，原缓冲仍由 WBM 持有 |
| 已有 31 个 DMA 未归还，当前索引空闲 | 仍允许第 32 个 | 拒绝，保留 WBM 空槽 |
| 首包 DONE 晚至第二次缓存失效，下一包尚未完成，另有独立满 MTU 完成 | 首包丢失，下一包误用旧标记，提前回填 | 首包交到 ifnet 边界，下一包暂扣，独立完整包照常交付，迟到后只回收一次 |
| 同一连接 4 秒内重复单信道查询 4 次 | 额外 4 次 WMI | 额外 0 次，保留原时间，第 5 秒重新实扫 |
| 扫描期间连接代次变化 | 读到旧结果 | 取消完成，旧回复不再更新当前列表和信号 |

广播 ARP、带软件校验的满 MTU IPv4 UDP、IPv6 组播邻居请求在两版从测试发送队列到 TCL、从 REO 到 ifnet 边界都逐字节一致。两版均拒绝解密状态不符、缺保护位及来源不符的三份包。没有改校验卸载、组播策略和认证检查。没有把上述两版都通过的检查当作 R66 功能增益。另已覆盖环回绕、CE 错包、地址错误、重复归还、迟到映射、同接入点重试无新映射、旧 TX/REO 所有权和内存压力。R62 和 R65 的相关回归也已跑过。

## 依据和限制

- 本机 C.11 只读清单 61 项通过，WCN7750 子树 65 项含 7 个 Linux 生成的 name，16 个 Wi‑Fi 文件摘要匹配。使用 R65 原有固件及 CE 布局，未引入新地址或固件。
- [同机 Probe](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/blob/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c/board/package/Ace6tWifiProbe.cpp) 和 [Net](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/blob/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c/board/package/Ace6tWifiNet.cpp) 仅用于比对。新生成器复用原有 receive 与两种映射解析，连接每轮和每个扫描数据回调最多轮询 4 条 HTT，超时参数为零。统计等待也分发指示。每次 peerCreate 前清旧索引并有界排空既有指示，同 BSSID 跨代且到达晚于新创建的指示若在协议上不可区分，仍需硬件确认。
- [OnePlus WCN7750 MSDU_END](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/qcom/opensource/wlan/fw-api/hw/wcn7750/v1/rx_msdu_end.h#L166-L178) 和 [接收端针对 DONE 未到的处理](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/qcom/opensource/wlan/qca-wifi-host-cmn/dp/wifi3.0/be/dp_be_rx.c#L653-L690) 为板级公开参考。R66 保留本机紧凑布局，归还前清已完成的标记，最多追加三次失效并复读。仍未完成的受检正常帧暂扣，不冒险复用。若固件永久不写 DONE，该缓冲会持续占用直至重新建环。持续异常可能减少接收容量。缓存维护开销和真实固件时序未知。未实现散片重组。
- 本地 22G100 XNU 的 bsd/net/ether_if_module.c 中 ether_demux 按目标地址设置广播或组播标记。测试只验证字节到达 ifnet 边界，未运行真实网络栈。
- 对照与候选均使用 arm64e-apple-ios18.6.0 实际配方。Net 和 Probe 各有 14、36 条编译警告，数量与 R65 相同。各自未解析外部符号集合与 R65 完全相同，Probe 的 22 个 Wi‑Fi 内部引用都在 Net 找到定义。R66 独立目标大小 472792 和 667568 B。最终链接和归档以 [核验清单](R66-checks.json) 为准。

## 同一接口上的配置恢复

- 旧进程只在链路变化时更新 en0 的网络服务。现在即使接口保持在线，也重新核对当前配置位置、服务标识和 DHCP 设置。合成切换的 43 次旧服务读取降为 0 次。新服务确有缺项后触发一次系统刷新。
- 当接口条目存在、DHCP 的 IPv4 设置持续没有发布时，重新应用当前配置一次。旧逻辑刷新接口一次却没有重新应用设置。手动设置、明确排序、VPN 和查询失败都不能进入强制恢复。配置变更后重新计时，不注入 IP、路由和 DNS。
- [Apple 对租期的说明](https://github.com/apple-oss-distributions/configd/blob/29a825272b521f6450b3d65347ddfd6e688ee181/SystemConfiguration.fproj/SCDynamicStoreCopyDHCPInfo.h#L90-L99)允许到期时间缺失。起租时间有效、未发布到期字段、租期选项缺省或明确为永久且经过多次缺项确认时，允许向系统请求一次刷新。有限租期缺结束时间、缺必要的时间证据或未来时间仍被拒绝。路由判断对照 [Apple DHCP 客户端](https://github.com/apple-oss-distributions/bootp/blob/f63fb97f96c42d571b649f6f36fa9b263a0bb410/IPConfiguration.bproj/dhcp.c#L4578-L4610)。
- 对照只证明程序选对了目标，模拟接口接受了调用。没有配置守护进程在手机上执行后的返回和状态确认。WebKit 子进程另有 20 次拒绝记录，原文受旧控制台长度限制，未定位具体条件。没有更改沙盒、权限和证书验证。

## 队列压力与已知缺口

[批量收发用例](../tools/tests/r66/net-bulk.inc)覆盖 1,100 字节的 OFFER、1,213 字节的 ACK、一组 DNS 请求与响应、1,514 与 1,513 字节的 TCP 帧。在最多 7 个 mbuf 的模拟压力下，50 轮各 127 帧到达 ifnet 边界，共 6,350 帧与预期一致，900 次重试，无未释放 mbuf。使用文档专用地址和构造报文，未访问真实网关或服务器。

**未验证**。另保留一个重复回执反例。模拟 32 槽都已正常回收，重放第一份回执，复用前被拒绝。复用后再次注入，地址与 cookie 都相同，新包的 pending 被清掉，完成数变成 33。该注入不等同于一次合法的迟到回执。R62 没有观察到这种重复投递。测试明确打印该限制，不将其计作跨代防护通过。

- [原厂描述符索引](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/qcom/opensource/wlan/qca-wifi-host-cmn/dp/wifi3.0/be/dp_be.h#L67-L83)用满 20 位。未确认转换配置前不将高位改成代次。
- [原厂归还来源检查](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/qcom/opensource/wlan/qca-wifi-host-cmn/dp/wifi3.0/dp_tx.c#L8523-L8567)区分 TQM 与固件。R66 对标准完成路径检查地址、cookie 和 pending。单项状态路径仍缺 pending 检查。两处仍需按实际环格式确认来源、内部错误和转换状态，错误完成不能直接释放缓冲区。

## 重跑

从集成后的候选根目录运行，R65_ROOT 指向对应的隔离对照目录。两个输入目录均须先按本项目流程完成暂存。

```sh
source env.sh
K=port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree/build/plr-touch/plr-peripherals
D=$(mktemp -d)
rustc --edition=2021 -D warnings tools/tests/r66/net.rs -o "$D/net"
"$D/net" "$PWD" "$D/ab" "$PWD/$K" "$R65_ROOT/$K"
```

## 实机基线

主目录最后实机、pending 和 touch-staged 均为 R62 f4aff8b5186474d0，SHA-256 412623a6f89556627c36a141e290ff3117afc5164e6d133ba6fd7cacabb4f010。R65 隔离目录 pending 9cd56ad020ba9e18，touch-staged 160eee43b59a87e4，SHA-256 174df8cd1cb20b9d8732dbb3b912978352ba3a3018e843f2acefe737636be016。两份镜像均已独立只读重算。README 中 R57 已落后。此处不代表后续主线 R66 包号。

日志原件在 `~/Library/Application Support/Ace6T-iOS18/DeviceLogs/R62/f4aff8b5186474d0/terminal-20261220-112105-963771060/`，进入目录执行 `shasum -a 256 -c SHA256SUMS`，22 项一致。R62 在 5180 MHz 完成 DHCP 四步并取得 IPv4，之后有 8 次非空扫描。用户反馈仍不能上网。USB 累计 overflow / contention / transport 为 0 / 9675 / 0 B，OS 丢失总数未知。最后完整 FXUI 主机日本时间 10:51:59.606，设备回调单调时间 1000888464 µs，至末包主机单调缺口 1737.457 秒。取址在缺口内。不能据此把本轮离线边界归因为 R62 的唯一故障。还缺同镜像、同一连接代次的网关 ARP 应答、路由、DNS、外网双向收发及持续扫描与重连证据。
