# 一加 Ace 6T 第 46 轮实机记录

[首次进入 Hello 的现场照片与北京时间记录](HELLO-46.md)

D74AP 22G100 触控版 a6a9f60bcdbb07eb 首次显示会切换语言的 Hello。机主确认底部提示 Press Home，底部上滑后仍停留在欢迎页，另有花屏、低帧率与旧式状态栏。尚未确认桌面交互或本轮恢复到 ColorOS。可查阅[原始日志](out/a6a9f60bcdbb07eb/xnu.log)、[主机收件时间](out/a6a9f60bcdbb07eb/live.log)和[重新判读的摘要](evidence/merge-47/read46.txt)。

三卷实收 8,659,980,407 字节。第 834–835 行 lsd 枚举到 52 项，1041 行 SpringBoard 自身记录成功，1131 行 Setup PID 290 启动。第 45 轮因应用记录为空触发的 removeObject 异常没有再出现。

第 1182–1184、1268 行已收到传感器和 HID 单指、松开、双指报告。这些行只记每类首次事件，不能确认上滑轨迹或应用应答。实发 ADT 有 iPhone15,3、D74、2796、3 倍缩放、灵动岛和圆角数据，却缺整个 buttons 节点。原版 D74AP 对应的 home-button-type 为 2。RAM Data 模板未列 MobileGestalt 缓存。

第 1185、1491 行记录 T200 20 帧、T300 88 帧，约每秒完成 0.68 次 CPU 拷贝。两端提交与退队数量相同。第 137、138、230、231 次交换在两次显示关屏请求附近校验失败。why=2 尚不能区分空白请求、图层状态或表面组合，不能据此判为花屏原因。

03:02:49 首个 SpringBoard PID 26 以 SIGABRT 退出。原版 [22G100 调用点](evidence/merge-47/metadata-46.txt)把 knownExtensions 返回的扩展集合带进元数据处理。0x25310b9f8 已加入 bundleIdentifier，0x25310ba04 获取 containerBundleIdentifier，0x25310ba18 再调用 addObject 时值为空。具体扩展及缺值原因未明。PID 387、395、406 同为 SIGABRT，缺独立首栈。PID 419 在 MobileGestalt 调用中被 watchdogd 终止，PID 426 重启后恢复应答，累计 34 次。

03:06:25 watchdogd 收到休眠通知并暂停。03:06:32 系统报告 Idle Sleep。03:06:33 [第 1916 行](out/a6a9f60bcdbb07eb/xnu.log#L1916)记录 sched_prim.c:8763 的首条 panic。第 180 行 CPU 注册数为 1，SMP 为 0。ArmCpu.cpp 的 ml_cpu_init_completed 仅在最后一个副核启动并启用 armcpu-edge 后调用，当前启动方式不会走到那里。XNU 的 sched_override_available_cores_for_sleep 要求 pcs_init_completed 为真。屏幕 CPU SLEEP 是睡眠入口标记。Mac 于 03:08:06 报串口断开。
