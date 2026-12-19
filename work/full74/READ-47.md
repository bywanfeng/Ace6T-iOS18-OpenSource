# 第 47 轮合并触控候选

[临时镜像 b00c267f6d0793b2](out/b00c267f6d0793b2/boot.img) 已完成[设备树及内核回读](evidence/merge-47/build.json)，尚未上机。上一轮的 [Hello、SpringBoard 和 CPU SLEEP 记录](REVIEW-46.md)单独保存。

[板级配置](../../port-full74/device/board.toml)参考[UniXNU 全面屏说明](../ios18/upstream/docs/zh/guide/mobilegestalt.md)及 22G100 原机设备树。主屏幕按钮类型取 2，列出音量和侧键，省略实体 Home。机型、灵动岛位置、缩放与触控变换保持原值。实机需看 Hello 底边提示及一次上滑能否进入语言选择。

当前单核启动无法完成系统休眠及唤醒。sleep-disabled 取 1，IOPMrootDomain 读取该配置后在休眠前拒绝系统睡眠，待机耗电可能增加。保留正常的看门狗、温控及调度器断言。设备树对比另有 UniXNU 自动更新的随机种子与本次构建生成的临时 ID，已验证两项的长度和更新情况。启动参数、信任缓存和三卷传输计划沿用第 46 轮。

[显示读取](../../port-full74/device/package/PlrDisplay.cpp)采用 [UniXNU](../xnu-build/source/GopFramebuffer/NativeLegacyDisplay.cpp) 及[同机代码](../board/pinned/UniXNU-ace6t-ios27/board/package/GopFramebufferLegacy17/NativeLegacyDisplay.cpp)的只读缓存映射，读取前清理缓存，无法映射时回退。面板按地址对齐成对写入，保留原坐标映射。已通过两种屏幕布局和带填充行的[像素比对](evidence/merge-47/pixels.txt)。USB 接通期间日常进度走串口，保留异常屏显。待确认真机帧率、花屏和状态栏样式。

松手且触摸总线空闲后，最多 16 次读取本机触控事件客户的 DebugState。PLR touch 记录累计 HID 成功数、入队、丢弃与队列位置。-1 表示没有可读字段。队列变化无法单独证明设置向导处理了手势。PLR copy 在指定帧打印映射准备和像素传送耗时，含调度等待。按 PID 最多保留 4 次 SpringBoard 中止的退出栈，首条 panic 继续由 USB 直发。原版扩展容器标识为空的具体记录仍待定位。
