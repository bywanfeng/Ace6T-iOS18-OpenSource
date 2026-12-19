# PLR110 R57 电池历史与设置图标

**R56+ 真实采样正常，统计图和图标仍待实机验收。** R57 增加两个电源属性和回读日志。没有写入历史记录、补造电量曲线或更改充电策略。

## 可复核的实机证据

归档 `work/full74/out/f32ca18d2e079845`，iOS 18.6.2 / 22G100。

- `xnu.log` 第 191、217、296、1613、2140、2658、3009、3358 行显示燃料计启动，打印了 7 组读数，末次计数为 300。约 25 分钟内电量整数均为 38%，实际剩余容量依次为 2810、2810、2801、2788、2782、2788、2794 mAh。没有读失败日志。供电在线时电流仍然出现负值，不能从电流正负认定插拔。
- 第 1527、1770–1774 行记录 `PerfPowerService[80]` 线程数越过 32，线程 6905 在约 105 秒内占用 86% CPU，其中用户态 87.84 秒。短进程名无法区分 PerfPowerServices 与 PerfPowerServicesExtended。整轮还有 52 次 watchdogd 记录前台应用被拒，其中首末为第 678、3528 行。两类事件值得复查，尚不能据此归因图表或重启。
- 第 561 行对照 `live.log` 第 1168 行，手机 UTC 为 2026-12-16 06:48:32，主机于 2026-12-19 16:54:05 +09:00 收到，偏差约 73 小时。需排查跨启动时间回退和统计窗口。启动时无网络，不能假定日期已校准。
- 原生 OS 的 BatteryUsageUI 引用 PowerLog、BatteryQueryForResponderService 和错误文本 `error querying battery data`。实包的 `com.apple.powerlogd.XPCService.xpc` 由 PerfPowerServicesExtended 提供。错误文本来自原版程序静态检查，本次没有捕获查询结果。采集应包括 PerfPowerServices、PerfPowerServicesExtended、powerlogHelperd、powerd、Preferences。先核对实际日志，再判断是否存在数据存储、时间窗或绘制失败。

## 修改与检测

[PlrBattery.cpp](../port-full74/device/package/PlrBattery.cpp) 参照本地 Nuwa 的 `ShengBattery.cpp` 第 209–230 行以及 22G100 powerd 的属性名，使用已校验的电量计 full 值发布 NominalChargeCapacity，单位 mAh。只在 PMIC 报告有效时发布 AppleRawExternalConnected。PMIC 失效时从驱动属性字典及 IORegistry 同时移除，避免残留。原本百分比计算及 PMIC 充电命令路径保持原状。

实际 IORegistry 回读以 `ncc` 和 `rawext` 追加到原采样日志。有效读数应满足 ncc 等于 full，PMIC 有效时 rawext 应等于 ext，失效时 rawext 应为 -1。供电状态变化时也打印。使用已有的 arm64e-apple-ios18.6.0 编译记录，语法检查及独立对象编译通过。现有的 5 条整数转换告警来自 PlrGaugeBus.hpp 和原有电流、温度转换。新增的两个符号引用已在原 libPlrTouch.a 其他对象中使用。[最终镜像](R57-checks.json) `6e1ef5e93d214c36` 已核对回读格式、8 个诊断进程和 3 个图标服务 CI 选项。尚无同包实机读数。

```sh
python3 -B tools/check-plr-power.py f32ca18d2e079845
python3 -B tools/check-plr-power.py touch-staged
```

[脚本](../tools/check-plr-power.py) 复用同目录蜂窝工具的包和采集记录校验，并通过只读 APFS 读取原版 22G100 文件。输出 `boot` 用于区分归档。R56+ 已运行验证。新包应有 `kernel_readback_format_present`，运行后 `readback_samples` 应大于零且 `readback_mismatch_lines` 为空。最终仍需验证系统实际返回历史分桶、设置界面图表可见且与真实变化相符。只有一条电量百分比或回读成功不能证明统计图成功。

## 设置图标

原版 OS 的 `/Applications/Preferences.app/Info.plist` 声明 AppIcon 和 AppIcon60x60，存在 18673 字节的 AppIcon60x60@2x.png 和 632568 字节的 Assets.car。该包不在 staged_system_apps。R56+ `xnu.log` 第 262 行的挂载成功和第 656–659 行 iconservicesagent 的目录读取成功，没有证明下层文件可由图标服务打开。原来的挂载探针只检查三个 staged 扩展。原版文件检查也无法证明运行时图标解码正确。

R56+ 打包缓存未给 iconservicesagent 注入 CI_ENABLE 环境变量。新包复测应核对 `iconservices_ci`、下层文件可见性、iconservicesagent 与 Preferences 的报错。分别验收桌面上的“设置”主图标和“设置”内部列表图标，两者资源来源可能不同。不得将仅存在图标文件或启用渲染选项作为恢复证明。
