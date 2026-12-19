# 第 50 轮合并候选 · 电量、写屏和息屏

[82f5e9074fafcfe9](out/82f5e9074fafcfe9/boot.json) 已构建，尚未实发。[镜像回读](evidence/display-50/build.json)核对了内核、启动参数、设备树和固件。保留第 49 轮的八核、A829 缩放、触控、看门狗和三卷。最近实发仍为 [dfa2b4aabce4be5a](REVIEW-49.md)。

## 电量从哪里来

第 49 轮没有发布一加电量计数据。机主观察到 iOS 显示低电量、返回 ColorOS 正常。缺少本机读数时不能用这个图标推断电池损耗或息屏原因。

- [实机设备树](../../device/live.dts#L24547)指向 NFG8011B，地址 0x55，[引脚](../../device/live.dts#L3947)为 GPIO68 和 GPIO69。移植[同机代码 a92ee1d8](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/blob/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c/board/package/Ace6tBattery.cpp)，按本机 [PlrGaugeBus.hpp](../../port-full74/device/package/PlrGaugeBus.hpp) 每轮读完恢复引脚，不改充电参数或电量计配置。
- [PlrBattery.cpp](../../port-full74/device/package/PlrBattery.cpp) 每 5 秒尝试一组读取。0x2c 是电量百分比，0% 为有效值。沿用同机实现，以百分比和 100 发布 CurrentCapacity、MaxCapacity，另用 AppleRawCurrentCapacity、AppleRawMaxCapacity 传剩余和满充容量。无响应或数据异常时不发布新值。首次失败后尚无电源服务，已成功后再失败则上一次读数可能过时。
- [原包 powerd](evidence/display-50/power-source.log) 在 0x100038878 枚举 IOPMPowerSource，0x100038d38 使用该类型准备首次匹配通知。[容量字段](evidence/display-50/capacity.log)在 0x1000096cc 检查 BatteryInstalled，成立后在 0x100009784 和 0x100009798 读取两项容量。外部供电与充电状态另行读取。没有接入 PMIC GLINK，不从电流正负推断充电。
- [主机总线测试](evidence/display-50/gauge.log)覆盖 0%、1%、50%、100%、无效数值、八处无应答、重试及引脚恢复。ColorOS 可能平滑或校准电量，少量差值需要结合时间和原始值判断。

## 显示与息屏

[第 49 轮实测](evidence/launch-49/hardware.json)首帧 532.862 ms，最后读写及等待占 516.611 ms。T180 至 T200 每秒完成 1.75 帧。此次使用[同机写合并方案](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/blob/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c/board/board.toml#L274)，[控制台补丁](../../port-full74/device/patches/xnu/plr-display-50.patch)与 [IOKit 映射](../../port-full74/device/package/PlrDisplayOwner.cpp)共用缓存属性，只覆盖已确认的 0xfc800000 像素窗口。保留 CPU 最后一次写屏。[像素测试](evidence/display-50/scale.log)按 5376、5120、5088 字节三个行距核对 3,561,600 个像素，保留行边界和不透明 alpha。

第 49 轮第 55 帧退队后两次请求被拒，随后内屏请求 powerstate 0。串口仍收到 68 轮 8/8 应答。尚未确定两个拒帧是否为置黑请求。本轮记录实际图层、掩码、尺寸和选项，保留原校验。仅在新建的 RAM Data 上独占创建 [SpringBoard 亮屏偏好](evidence/display-50/prefs.log)，已有文件不覆盖。此举用于避免操作中自动锁屏，未实现独立的硬件唤醒驱动。

## 电脑演练

[传输日志](evidence/display-50/full/82f5e9074fafcfe9/wire.log)记录 38 段、8262 块、8,659,980,407 字节，接收端校验通过。[候选内核控制台](evidence/display-50/full/82f5e9074fafcfe9/smp-main-console.log#L262)显示 D74OS 根卷挂载、三卷发布、八核就绪和看门狗注册。[执行记录](evidence/display-50/full/82f5e9074fafcfe9/smp-main.json)中的 console_wc 为 1。模拟没有电量计应答时，驱动记录 reg=6、samples=0，后续启动继续。

随后从本镜像的 CPU_ON 快照恢复，只将 0x55 的应答接到[模拟电量计](evidence/display-50/gauge_model.py)。驱动按顺序读取八个寄存器。[模拟日志](evidence/display-50/full/82f5e9074fafcfe9/smp-gauge-console.log#L71)收到 67%、3968 mV、−250 mA，均为合成输入。[两次执行摘要](evidence/display-50/summary.json)记录同一电源对象依次调用 setCurrentCapacity(67)、setMaxCapacity(100)、updateStatus 和 registerService，随后正常到达看门狗注册。这个模型只应答总线，不写入驱动返回值。

Unicorn 使用合成时钟、GIC 和轮流执行的虚拟 CPU。GPU 时钟在模型中关闭。程序在看门狗注册后结束，未验证用户态打开、真实多核性能、显示帧率、触控交互或电量图标。所有模拟日志单独保存在 evidence 中。

## 一次实机判读

| 观察项 | 看哪些记录 | 判断边界 |
| --- | --- | --- |
| 电量 | PLR battery polling、n、soc、mV、read failed | polling=1 只说明定时器启动。先拿有效读数对比状态栏，再判断总线还是用户态。reg=ffffffff 指总线准备失败，reg=0 指数据校验失败，其余为失败的寄存器。 |
| 性能 | PLR copy F1/F16、A829 frame、result row、PLR scan | dst=400 对应写合并，旧版为 100。先比较 store_us 和总耗时。扫描计数与完成写屏速度分开，不把单次读数换算成刷新率。 |
| 息屏 | PLR Data display prefs rc、PLR swap、powerstate、看门狗、帧号 | 偏好 rc=0 只证明已写入。若申请息屏后仍有服务应答，先看显示请求能否恢复。blank 字段标记候选空帧，不能当作已成功显示。 |
| 交互 | 上滑后界面变化、触控入队、SpringBoard 退出栈及后续应答 | 以通过 Hello 和持续操作为准。第 49 轮首个 SpringBoard 的 LockedContentServices 空容器标识异常仍待处理。 |

[Mac 摘要程序](bootresult.py)保留最近有效读数和读取失败的先后关系，以及关屏请求后的整轮应答次数。[解析测试](evidence/display-50/report-test.log)区分第 49 轮历史回放和合成电量输入。
