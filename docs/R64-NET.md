# R64 · 07 Wi-Fi 数据面

**已改待实机**。离线对照已定位发送环回时的阻塞、同批接收缓冲重复交付、接收分配失败即丢帧。R62 同轮缺少逐项硬件计数，不能确定上网失败由这些路径触发。未连接设备。路由、DNS 发布和 WebKit 启动属于单独的核验步骤。

## 输入和证据

- 主工作区最近实机、`pending` 和 `touch-staged` 均为 R62 `f4aff8b5186474d0`，镜像 SHA-256 `412623a6f89556627c36a141e290ff3117afc5164e6d133ba6fd7cacabb4f010`。根 README 的 R57、SAFETY 的更早启动记录已过期。参照 主工作区的 `docs/R62-DEVICE.md`。
- R63 隔离副本 `pending=9cd56ad020ba9e18`，`touch-staged=24ba9d8c4507be2b`，后者镜像 SHA-256 `31e1c1c38dba54998912ddc7f072a92d5872dff20daabc316916097cbbe9352b`，未上机。R64 本模块交付前副本 `pending=9cd56ad020ba9e18`。整包编号以[最终记录](R64-RESULTS.md)为准。
- 只读终态目录 `~/Library/Application Support/Ace6T-iOS18/DeviceLogs/R62/f4aff8b5186474d0/terminal-20261220-112105-963771060/`，在目录内运行 `shasum -a 256 -c SHA256SUMS`。22 项相符。原始流 SHA-256 `4b62b7ca9c587a4474e63a7ba2b2a4b81267e1628e8e004f9ce382640f556ae6`。只统计终态。
- 主机日本时间 2026-12-20 10:41:47.761–11:20:57.009。USB 最后累计溢出 0、争用 9675、传输 0 字节。OS 丢失数量未知，未见 0x700。末条 FXUI 主机收到时间 10:51:59.606，设备回调单调时钟 1,000,888,464 µs。按主机单调接收索引，至末包缺口 1737.457 秒，墙钟差 1737.403 秒。
- 主机 10:54:18.100 收到第 1 代 5180 MHz 关联，10:54:21.117 收到 BSD IPv4，DHCP 1→3→7→f。末次 wlan v2 样本 19，req 2160、scans 32、reads 464、joins 1、events 41、errors 610，后者含枚举结束等 ioctl 返回，不能当成丢包数。连接后八次列表数量 22、5、32、7、21、8、27、26。机主确认无法上网。此时 FXUI 已停更，无法将页面失败直接定位到驱动。

## 对照和实现

1. [同机 iPadOS 17](https://github.com/zhangxucheng018/UniXNU-ace6t/blob/f40f949963b5e7e9f4622ce301a36cda573add6f/README.md#L25) 作者在开放网络记录 DNS、TCP、HTTP。[同机 iOS 27](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/blob/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c/README.md#L39-L53) 作者记录 Safari HTTPS，并保留关闭重开后的扫描问题。两仓 Wi-Fi 文件均标注 BSD-2-Clause-Patent。R64 生成器使用的 [Net](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/blob/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c/board/package/Ace6tWifiNet.cpp) 和 [Probe](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/blob/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c/board/package/Ace6tWifiProbe.cpp) 已与固定公开版逐字节比对。只在生成阶段修改。
2. 一加公开 B16 的 [dp_be_tx.c](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/qcom/opensource/wlan/qca-wifi-host-cmn/dp/wifi3.0/be/dp_be_tx.c#L1827-L1888) 分开使用数据地址、软件 ID 和 TCL 环槽。[hal_api.h](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/qcom/opensource/wlan/qca-wifi-host-cmn/hal/wifi3.0/hal_api.h#L2240-L2268) 限制源环头不得追上尾。两者有 ISC 形式许可。只取设计依据，维持本机既有寄存器、固件、加密校验、控制帧与 DMA 范围。
3. [nuwa 的 WifiNet.cpp](https://github.com/pubglite55/UniXNU-nuwa/blob/3a90d559b9b390a7382b094af158eec246d3623c/package/WifiNet.cpp#L550-L592) 为 BSD-2-Clause-Patent。参考其 2 字节头部空间、先交付已排队批次再尝试一次分配及每批最多 64 帧。PLR110 维持单段申请，实际 22G100 的 `m_allocpacket_internal` 可将 1514+2 放入一个 cluster。先验证 mbuf 可用范围再拷贝，保持 BPF 的以太网头与 ifnet 的 IP 正文分离。分配失败后仅在链路仍开启时重试，仍有失败可能。arm64 的 `ip_input.c` 对齐修正宏为空，无法由未对齐断言发生过掉包。

| 主机输入 | R63 输出 | R64 输出 |
| --- | --- | --- |
| TCL 环回，0 号 DMA 仍由硬件持有，其余已归还 | 0 帧提交 | 30 帧按序提交，原缓冲未改，留一格 |
| 两个有效 REO 回执，各重复一次，含跨接收环 | 交付 4 次，重挂 4 次 | 交付 2 次，重挂 2 次 |
| 单个可用 mbuf，42 字节 ARP 和 1514 字节帧 | 交付 1 次，错误 1 次 | 交付 2 次，错误 0 次 |
| 并发两个 UDP/53 请求，按原顺序应答 | 关联到 1 次 | 关联到 2 次 |

发送保留原有代次提交与失败回滚。硬件回执必须同时匹配 cookie、地址和占用位。另测逆序归还、错误地址、错误 cookie、重复回执、32 个阻塞位置、非法尾指针、链路在接收批次送出时断开、同批 WBM 重复归还，以及后续批次同槽合法复用。最终版先校验同一批中的所有 REO 目的环和 WBM 回执，确认完整后按唯一缓冲区统一交付与发布。只覆盖这次有界快照，不能据此承诺辨认重新分配后的陈旧同地址回执。未修改硬件 offload、分片重组或目的单播过滤，未观察到能把具体失效归给这些路径的 R62 记录。

## 仅诊断

- `PLR wlanflow v1` 的计数按连接代次累计。DNS 只匹配地址、端口、ID、方向和时限。16 个在途记录，15 秒超时，TC、RCODE 和带答案计数的正常头分别归类。dns_ok 只描述头部，系统解析结果仍须核验。TCP 表上限 16，30 秒截止。仅匹配完整 DHCP 记录对应的跨子网 IPv4 流，核对 SYN、SYN-ACK、起始序号、首批连续客户端字节和对端 ACK。bidir 要求双向数据，port443 为其中服务器端口 443 的子集。计数不证明公网、TLS、证书、WebKit 或网页可用。UDP/443 也无法单独证明 QUIC。分片仍交给系统，匹配器跳过分片，遇租约变化清空在途匹配。evict 为两表满时的替换总数。
- `PLR wlanring v1` 的 pending 为当前在途缓冲数，moved 为当前连接绕开占用缓冲后的已提交数。completed、invalid、duplicate 为无线 worker 的缓冲归还、无效 TX 回执和重复接收回执数，rxretry 为网络接口侧累计分配重试。不能将 DMA 归还推断为对端收到。流量记录在 TX 提交前和 RX 交付系统前采样，须同时对照提交数与 ifnet 错误。
- 最关键的未验证项是同次连接有无网关 ARP、默认路由、DNS 解析、跨子网双向传输及独立的页面进程启动。不能把零跨网 TCP 视为所有业务失败，IPv6、无完整 DORA 的租约续期及仅 UDP 等均不在该指标内。

## 复现

在 R64 隔离副本根目录执行，下列对照需要保留 R63 本地构建目录。脚本核对三份旧版源码摘要，提取真实生成的收发函数及轮询闭包，替换时钟、MMIO、DMA、队列和 ifnet 为内存夹具，使用 ASan 和 UBSan。仅源码检查不需要上游板级依赖。

```sh
source env.sh
export TMPDIR="$PWD/../wifi" CLANG_MODULE_CACHE_PATH="$PWD/../wifi/cache"
mkdir -p "$TMPDIR"
old="../../r63-scratch/isolated/port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree/build/plr-touch/plr-peripherals"
"$PLR_PYTHON" -B tools/tests/r64/test-net.py --source
"$PLR_PYTHON" -B tools/tests/r64/test-net.py --control "$old"
```

R64 最终 `plr_wifi.py` SHA-256 为 `965767668f39aaf04d756b3089864a6cd3b688ccf880c6aad921f3180b82d404`。同设备 [OnePlusOSS 回收核对](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/6265826aa0a52ea9a3bb60a84c3164dd61e282c7/vendor/qcom/opensource/wlan/qca-wifi-host-cmn/dp/wifi3.0/be/dp_be_rx.c#L550-L596) 对照了描述符占用和物理地址。本项目保留原接收校验。CE 等待中已有 REO 工作时推迟单独的 WBM 重挂，留给合并处理。满批校验失败时向上传递错误，不向系统交付半个批次。真实描述符持续损坏仍可能令该次连接中止，不会跳过坏项强行续用。

| 同一 R64 内存对照 | 合并前 | 合并后 |
| --- | --- | --- |
| 同一槽位同时收到 REO、WBM 归还 | 重挂两次 | 重挂一次 |
| 一个合法 REO 及 WBM 正常、错误、正常三项 | 交付 1，返回成功，软件尾 32、硬件影子 24，补充头前进 4 | 交付 0，返回 EPROTO，两尾均 24，补充头不变 |
| WBM 环回和恢复 | 单独批次未涵盖跨来源 | 验证 1023 条归还、128 个缓冲区、坏记录反复出现和后续正常批次 |

该轮独立 arm64e 编译新旧 Probe 各有 36 条警告。整包取证见[最终记录](R64-RESULTS.md)，与自定义 DHCP 助手的配合见[配置恢复](R64-STATION.md)，外网与浏览器的独立检查依据见[实机对照](R64-NETCASES.md)。

## R62 取址后 WebKit 启动拒绝 · 仅诊断

在同一 R64 副本根目录运行 `source env.sh` 后执行 `"$PLR_PYTHON" -B tools/tests/r64/test-r62-path.py`。脚本默认读取上文的终态目录，也可提供该目录的只读副本路径。脚本固定校验 boot.json、xnu-usb.json、xnu.log 和 xnu-rx.jsonl。接收索引 SHA-256 为 `22e577338b6fc9d895ad126fc00249183479acd8f52393918f14a7c2a24ac290`。1,088,011 个接收块的偏移、长度、首末时刻及单调顺序一致，终态无残行。原文与索引分开核对，不混用其他快照。

主机收到 DHCP 四阶段的日本时间为 10:54:18.310、10:54:18.355、10:54:19.362 和 10:54:19.398。以 10:54:21.117 的 BSD IPv4 记录为基准，核对每个启动拒绝前缀首字节所在接收块。表内墙钟为日本时间，相对量取主机单调时钟。脚本以九位 HHMMSSmmm 输出墙钟，未推算设备发生时刻。

| WebKit 组件 | 不同 PID 数 | 首条接收 | 末条接收 | 距 IPv4 的首末时差，秒 |
| --- | ---: | --- | --- | --- |
| WebContent | 16 | 10:55:36.882 | 10:57:21.947 | 75.766–180.832 |
| Networking | 2 | 10:55:36.962 | 10:55:38.166 | 75.846–77.050 |
| GPU | 2 | 10:55:36.985 | 10:55:38.218 | 75.869–77.102 |

只识别从行首开始的 AMFI enforcing 内核记录，匹配明确的启动拒绝、目标 PID、完整系统扩展路径以及与路径一致的 WebKit 角色。本次 12 行中 5 行有拼接，另 8 个完整前缀均紧接上一段 255 字节的输出。20 条记录分别对应 20 个 PID 和 20 个主机接收时间。测试检查了 FXUI、FXLOG、其他正文引用、目标名不符、截断、非紧邻及连续四条的情形。该长度规则仅适用于这份固定归档。

最后一条 FXUI 先于 IPv4 记录 141.513 秒。取址后至末包的 1595.944 秒内，内核记录中有一条涉及 MobileSafari 的 RootDomainUserClient 事件，无 FXUI 或 FXLOG 行，无 wlanip、wlanpath、wlanflow 计数，也未找到 TCP、UDP、DNS、TLS、HTTP、ARP、QUIC、router 字样。该结果只能说明日志没有相应证据。WebKit 组件的启动拒绝可独立影响网页，不能据此认定网卡已通或中断，也不能确定每个 PID 的请求方、页面尝试次数和应用体验。没有更改启动约束或其他系统安全机制。
