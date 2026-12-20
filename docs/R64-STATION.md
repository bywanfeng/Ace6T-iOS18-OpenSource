# R64 · 07 取址后的路由和 DNS

**已改待实机**。R62 的地址分配、日志缺口和 WebKit 启动拒绝见 [数据路径](R64-NET.md)。当时系统实际使用哪条默认路由、是否拿到可用解析结果均未知。本次修复下列能在主机重现的状态错误。网络访问的把握仍受 WebKit 和真实无线收发限制。

## 先确认所选服务

- 同机 [iOS 27 注册助手](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/blob/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c/board/package/Ace6tWifiConfig.c#L74-L88) 已固定。适配器 [plr_station.py](../port-full74/device/scripts/plr_station.py) 在生成前校验 SHA-256 `14d2e6ee4b8794893247acc8ea69e8619915496139c5c14b56a901fd0afea6c9`，上游文件保持原样。
- 旧版在全局配置里取首个匹配。现在按当前网络位置的启用状态和顺序选择，拒绝并列歧义、跨位置绑定及未知状态。只有确实找不到候选才允许原有的空盘首次注册。查验已有服务时不会重新建位置。
- [Apple PreferencesMonitor](https://github.com/apple-oss-distributions/configd/blob/29a825272b521f6450b3d65347ddfd6e688ee181/Plugins/PreferencesMonitor/prefsmon.c#L1581-L1613) 分开处理 Commit 和 Apply。首次 Commit 成功但 Apply 失败时，[恢复逻辑](../port-full74/device/package/PlrStationService.h) 记录该次新建的服务、位置和原配置。不重复 Commit。确认配置未变、服务仍启用且两次明确缺 Setup 后，仅再通知一次。未知、已出现、换位置、配置改变或第二次失败时停止补发。
- 既有服务恢复及 DHCP 刷新遇到非阻塞锁竞争时，旧实现可能提前花完整个预算。现在只允许在尚未调用通知接口时重新走一轮判定。实际调用失败不重复刷新。首次注册有上面单独的事务规则。

## 有条件请求系统刷新

[PlrWifiConfig.c](../port-full74/device/package/PlrWifiConfig.c) 和 [PlrStationRenew.h](../port-full74/device/package/PlrStationRenew.h) 使用实际接口名、链路、地址、服务和未过期 DHCP 租约。只有连续三次同地址、同故障且时间跨度至少 10 秒才进入最后复核。采样倒退、间隔超过 15 秒、条件不明或恢复会中断计数。

1. 已是主服务时，核实系统缺路由或 DNS，且租约明确提供相应信息。无主服务时只处理缺网关，并要求全局 IPv4 和 IPv6 均明确无键，全接口未发现默认路由或可能接管流量的半网路由。缺权限时不干预。
2. [Apple IPConfiguration](https://github.com/apple-oss-distributions/bootp/blob/f63fb97f96c42d571b649f6f36fa9b263a0bb410/IPConfiguration.bproj/ipconfigd.c#L3374-L3408) 也接受无 Option 3 时从 Option 121 提取的默认路由。完整解析选项，要求唯一且下一跳可用，拒绝截断和歧义。按 [IPMonitor](https://github.com/apple-oss-distributions/configd/blob/29a825272b521f6450b3d65347ddfd6e688ee181/Plugins/IPMonitor/ip_plugin.c#L2487-L2523) 识别 AF_LINK 直连和接口作用域路由，不把它们当作缺路由。
3. [系统刷新按接口处理](https://github.com/apple-oss-distributions/bootp/blob/f63fb97f96c42d571b649f6f36fa9b263a0bb410/IPConfiguration.bproj/ipconfigd.c#L8451-L8478)。通知前重新检查同接口只有一个启用服务、自动配置、地址相同、故障尚在。只调用系统已有的 SCNetworkInterfaceForceConfigurationRefresh。每次连续连接最多实际通知一次，另有 120 秒冷却。没有手工安装路由、指定 DNS 地址或改写手工配置。API 成功只表示请求被接受。
4. `PLR wlanrenew v1` 中 issue 位 1 和 2 分别为缺路由和缺 DNS，rc 为本次调用或前置检查结果。验收需另看同一代次的系统状态、网关收发、真实解析、外部双向数据与应用结果。不要以没有打印此记录推断联网正常。

## 回归与限制

在隔离根目录先运行 `source env.sh`。使用本地固定依赖的完整检查如下。

```sh
work/venv/bin/python -B tools/tests/r64/test-station.py --local
work/venv/bin/python -B tools/tests/r64/test-bootstrap.py --local
```

主机使用实际注册和判定函数，替代系统配置后端。覆盖首次注册的 12 组场景、地址变更、系统状态不确定、锁重试、路由竞争、269 字节拼接选项及截断。已核 22G100 的 29 个 SystemConfiguration 导出和 arm64e 助手链接。公开源用于对照语义。22G100 设备端运行权限、系统实际更新和 Wi-Fi 列表稳定性仍未验证。
