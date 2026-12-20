# WCN7750 离线复核

R56+ `f32ca18d2e079845` 的同一份 `live.log` 在 16:53:06.387 记录 SMEM 调查，16:54:14.379 记录 wifid 看门狗服务未注册。F1 晚于调查 113.982 秒，F16 晚 185.616 秒。原同板 `Ace6tWifiProbe.cpp` 等待 15 帧最多 90 秒，超时只更新内存快照就返回，早于这次 F1。R57 已去掉这个条件并在 ADT 添加 wlan。R58 先启动 ADSP，再通过待处理的 WPSS 启动请求释放工作线程。阶段 6 可发布 Apple80211 站点并驻留，只有启动程序返回才有 boot phase 记录。

R58 的第二个候选包仅在首次扫描完成或出错时打印被动扫描汇总，继续在每个事件上更新内存状态。此前每条信标都可能触发首次扫描日志。未测量这项变更对吞吐和帧率的影响。

主机日志过滤器原来把 GLINK 三个长度和 DHCP 助手的十位 Unix 秒当成长数字。当前仅接收有完整边界的调查和状态格式，等长遮住助手的时间。通用 FXLOG、SSID、密钥与身份过滤不放宽。旧归档重放前后都保留 1 条 survey 及 1 条服务未注册，未发现站点、扫描、关联或租约成功记录。

```sh
python3 -B tools/tests/r58/test-wlan-log.py
python3 -B tools/check-plr-run.py f32ca18d2e079845
```

按 `wifi_adsp_released`、`wifi_survey`、`wifi_worker`、站点发布与命名、扫描、关联、DORA、助手有效租约的顺序核对。额外检查 worker failed、skipped、boot failed、network start failed、被动扫描失败、空扫描、无站点、配置失败和有链路但无 IPv4。重复状态行按观察次数计。配置成功不证明取得有效租约，租约也不能证明 DNS、HTTPS 或 Safari 连通。旧同板参考仅明确记录开放网络测试，不能外推到本机、带密码的 5 GHz 或 22G100。此次未访问无线设备。
