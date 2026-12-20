# R63 · R61-07 Wi-Fi 列表刷新与关联后无法上网

**已改待实机**。本轮改了扫描缓存、关联期间的调度、发送背压及网络配置助手的生命周期。列表稳定性把握中，恢复上网把握低。R62 已建立过关联并完成 DHCP，缺少默认路由、网关、DNS 和网页收发的连续证据。驱动队列满和扫描干扰均有离线依据，尚不能据此认定机主遇到的断网原因。

## 基线和采集边界

以 R62 隔离副本 `work/r62-scratch/isolated` 对应的 `f4aff8b5186474d0` 为对照，镜像 SHA-256 为 `412623a6f89556627c36a141e290ff3117afc5164e6d133ba6fd7cacabb4f010`。接手时主树 pending 和 touch-staged 均为该编号，R62 隔离目录 pending 仍是 `9cd56ad020ba9e18`、touch-staged 是 R62。R63 隔离目录最初 pending 是 `9cd56ad020ba9e18`，未生成 touch-staged。主树 README 的旧轮次和早期实机检查点不能代表最终接收窗口。R63 首版 ad5ed129dabefedb 在收紧发送、关联与配置重读之前打包，不能用于验证下述第二版。第二版的编号、反提结果及最终指针由对应整包记录另行绑定。

本地终态快照可按以下命令只读复查。原件留在本机。

```sh
snapshot="$HOME/Library/Application Support/Ace6T-iOS18/DeviceLogs/R62/f4aff8b5186474d0/terminal-20261220-112105-963771060"
(cd "$snapshot" && shasum -a 256 -c SHA256SUMS)
```

- 已校验清单。xnu.log 共 963,771,060 B，SHA-256 为 `4b62b7ca9c587a4474e63a7ba2b2a4b81267e1628e8e004f9ce382640f556ae6`。仅计该终态窗口，不累加同轮检查点或 live.log。
- 2026-12-20 主机本地时间 10:41:47.761 至 11:20:57.009，按 xnu-rx 的接收边界定位。末条 FXUI 于 10:51:59.606 收到，距结束 1,737.403 秒。设备端末次 uistream 单调时间为 993400071 微秒，接收时刻与设备时钟分开。USB 累计丢字节 overflow 0、contention 9,675、transport 0。未见 OS 丢日志通知，实际 OS 丢失数量未知。解码不完整 16、格式异常 81、孤片 50。
- 主机于 10:51:59.501 收到 ace6t-wifi-dhcp 因 long-idle-exit 结束的记录。随后 10:54:18.100 第 1 次关联进入 5180 MHz，DHCP 位图依次到达 1、3、7、f，10:54:21.117 出现 BSD IPv4。不能判定助手退出造成断网。此段已缺 FXUI，无法从没有应用报错推断网络正常。
- 32 条非空扫描中，关联后 8 次数量依次为 22、5、32、7、21、8、27、26。末次于 10:57:09.567 收到。快速变化符合机主反馈，但 R62 没有记录每次请求的覆盖范围，不能据数量推断特定请求类型，也不能把无记录时段视作稳定。已采样的控制事件没有明确显示超长消息失败。

## 实际改动

- `port-full74/device/scripts/plr_wifi.py` 仅在生成副本里适配。R62 一次跨频道的定向扫描会覆盖同频道其他接入点。R63 按 BSSID 合并，定向请求本次只交付匹配名称。宽范围扫描漏收时，旧记录按原始时间保留不足 35 秒，其他保留记录按 45 秒过期。新结果优先，沿用 128 条上限。GET 枚举到末尾后重读仍受原来的名称和频道约束。按 BSSID 和按名称两轮关联候选都排除 45 秒及以上的旧记录。未伪造时间、信号或扫描结果。
- 关联最初 15 秒使用现有缓存及时响应，可返回空集。之后有新鲜结果且最近成功的多频道非定向扫描已覆盖请求掩码时，关联状态 25 秒、未关联 18 秒内复用。未关联单频道仍执行实际扫描。掩码记录成功请求的频道范围，不能证明每个频道都收到了实际信标。关联后的被动扫描每批最多两个频道，两批间留 90 毫秒给 poll 和收发，沿用 145 毫秒的被动驻留参数。一次上层扫描最终只完成一次。整表耗时有可能增加，实际离频时长未知。
- 改用本地 22G100 的 ifnet pre_enqueue/start 与 ifclassq 调度。每个 mbuf 记录关联代次，旧代次出队丢弃。射频 worker 仍独占 TCL，暂存 FIFO 达 64 个即停取，降至 32 个触发 ifnet_start。排队错误及 EQFULL、EQSUSPENDED 原样交给系统。先核实 32 项 TCL 环的读写游标范围及对齐，再从暂存队列取包。只在最后写 doorbell 时持关联锁。若代次已变，撤销本批尚未发布的描述符，保留原先所有已发布槽的占用位，不跨网络重发。实际队列仍可能拒收。XNU 依据是 bsd/net/kpi_interface.c 的 ifnet_allocate_extended 和 bsd/net/dlil.c 的 ifnet_enqueue、ifnet_start_thread_cont、ifnet_dequeue，以及 bsd/net/dlil_output.c 的流量反馈。沿用 IFNET_INIT_NX_NOAUTO，不切换原生 Skywalk。
- `port-full74/device/package/PlrWifiConfig.c` 去掉 900 秒和取得租约后退出，配合构建端 launchd KeepAlive=true、EnablePressuredExit=false、30 秒重启间隔。接口仍由实际媒体类型选定。注册器复用原来的网络服务。配置助手改为通过已打开的 SystemConfiguration 句柄解析符号。只有同一关联连续两次明确缺失 Setup 接口键，且在非阻塞锁内确认当前集合、同一服务 ID、启用状态和接口名都匹配时，才调用一次 SCPreferencesApplyChanges 请求 configd 重读现有设置。这个调用通知整个偏好域，未 Commit 或改写任何现存服务。拒绝或缺 API 均不重复尝试。普通初始注册仍使用原有逻辑与退避。路由表只读 NET_RT_DUMP，不改默认路由、DNS 或现有服务参数。

## 仅诊断

| 输出 | 解释 |
| --- | --- |
| PLR wlansurvey / wlancache | 实际请求掩码、是否定向、分批次数、总耗时和完成结果，缓存命中另计。 |
| PLR wlanroute | 服务 Setup、主接口、Router、DNS 地址数组。route 值 1 为接口存在非 scoped IPv4 默认网关，2 为 scoped，3 为两者都有，0 为未找到，−1 为无法读取或格式异常。apply 为 −1 表示未尝试，0 表示重新通知调用成功，正值表示本地 errno。系统选路和真实可达性还须核验。 |
| PLR wlanpath | 当前关联代次的 DORA、地址和 DHCP 选项。匹配双方地址和以太网来源的网关 ARP。UDP/53 仅匹配最近一笔的地址、端口、事务与响应方向，含否定应答，漏计并发、加密 DNS 和 TCP DNS。 |
| PLR wlanip / wlanq | 双向 IPv4、IPv6、跨子网、TCP、UDP/443、接收拒绝和队列统计。按累计值看增量，wlanq 在接口范围内统计。wlanip 和 wlanpath 的发送计数为描述符准备阶段的尝试数，nativeTx 在本批交给固件后递增，接收计数在交给 ifnet 前，跨子网不保证公网，UDP/443 不能确认为 QUIC。 |

下一处硬阻塞是同一镜像上从准备联网到实际网页操作的连续证据。需同时核对默认路由与作用域、网关应答、真实解析结果、外部网页双向传输，查看扫描期间是否持续，另核对列表、关开和重连。纯 DHCP 或计数增长均不能验收。未新增主动外部请求。

## 离线复现

在 R63 隔离副本根目录运行。A/B 对照会逐项检查 R62 的三个生成文件摘要。

```sh
source env.sh
old="../../r62-scratch/isolated/port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree/build/plr-touch/plr-peripherals"
"$PLR_PYTHON" -B tools/tests/r63/test-wifi.py --control "$old"
"$PLR_PYTHON" -B tools/tests/r62/test-wifi.py --abi
"$PLR_PYTHON" -B tools/tests/r61/test-wifi.py --abi
"$PLR_PYTHON" -B tools/tests/r62/test-join.py
"$PLR_PYTHON" -B tools/tests/r60/test-namer.py --target
```

- 主机 ASan、UBSan 从新旧生成的函数抽取并执行。22 条合成记录遇定向扫描，R62 保留 1 条，R63 保留 22 条。近期重复宽扫描调用固件的次数从 1 降至 0。覆盖过期、空结果、失败、关开、迟到回调、SET 10 和 86 各 26 次单频道及多频道边界。
- 在主机队列允许接收 513 个合成包时，R62 第 513 个因本地队列满被丢弃，R63 经 15 轮暂停和恢复将全部包各交给 worker 一次。R62 对异常尾指针 256 和 7 仍准许取包，R63 拒绝。另测提交前代次切换、环回、保留在途槽、拒绝反馈、DHCP 四阶段和异常选项、ARP 配对、DNS 重复与截断、默认路由及 scoped、拒绝、错接口和截断记录。SC 内存回调验证连续缺失只通知一次，接口错配、禁用、锁冲突均不通知。主机替身没有运行 XNU ifclassq 或 WCN7750。
- R62 真实 arm64e 编译参数用于 R63 生成源码的独立对象检查。Ace6tWifiNet.cpp 为 463600 B、14 条警告，Ace6tWifiProbe.cpp 为 633120 B、36 条警告，21 项 Probe 板级导入均在 Net 中有定义。助手经 iOS 18 arm64e 独立链接检查。本地 22G100 系统卷 dyld UUID 为 f4396c50-3779-3662-affa-0d6fa3e22fd5，SystemConfiguration 的 1053 项定义中包含所需 22 项，运行时访问权限仍须验证。最终链接、签名、镜像反提与实机须看对应整包记录。

## 对照来源和许可

1. [同机 17 版说明](https://github.com/zhangxucheng018/UniXNU-ace6t/blob/f40f949963b5e7e9f4622ce301a36cda573add6f/README.md) 与 [同机 27 版驱动](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/blob/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c/board/package/Ace6tWifiNet.cpp) 用于核对原生服务、分阶段验收与本项目已有依赖。两仓固定版本根目录 LICENSE 均返回 404。27 版 Net、Probe 各自声明 BSD-2-Clause-Patent。配置助手上游文件没有单独 SPDX，不推断整个仓库许可，未额外引入上游文件。
2. [nuwa 扫描策略](https://github.com/pubglite55/UniXNU-nuwa/blob/3a90d559b9b390a7382b094af158eec246d3623c/package/WifiScanPolicy.h) 为 BSD-2-Clause-Patent，固定文件与本地 SHA-256 一致。借鉴按年龄保留及关联初期保护。 [asteroids 站点状态机](https://github.com/filipnavara/UniXNU-asteroids/blob/6a769f42b15bce5201d5b88e6305224ec285e374/drivers/Ath11kWifi/src/nw_sta.c#L593-L597) 只对照扫描与加入的互斥。仓库根声明 BSD-2-Clause-Patent，未复制其中的 Linux 驱动或 WCN6750 参数。
3. [小米 Pad 8 Pro FAQ](https://github.com/lenzhang/UniXNU-xiaomipad8pro/blob/db63836ae7da5cd70731462f93905010d8fcd364/docs/FAQ.md) 根许可 GPL-2.0-or-later，仅参考队列满导致持续重试的现象。 [K90 稳定性记录](https://github.com/iola1999/hackios-redmi-k90-annibale/blob/16d6cf8437c3a928d0ec5f1841c1b221f440e15b/docs/analysis/2026-12-01-rca-p3-wifi-stability.md) 根许可 MIT，仅参考事件时序和路由分层。未移植其他版本的消息结构或队列常数。
4. [Apple configd 1351.140.5 中的 SCPApply](https://github.com/apple-oss-distributions/configd/blob/29a825272b521f6450b3d65347ddfd6e688ee181/SystemConfiguration.fproj/SCPApply.c) 与[同版 PreferencesMonitor](https://github.com/apple-oss-distributions/configd/blob/29a825272b521f6450b3d65347ddfd6e688ee181/Plugins/PreferencesMonitor/prefsmon.c#L1597) 按 APSL 标头只读核对 ApplyChanges 的通知行为。未复制实现。
