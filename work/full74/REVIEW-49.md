# 第 49 轮实机复盘

实发 [dfa2b4aabce4be5a](out/dfa2b4aabce4be5a/boot.json) 合并了八核修复与 GMU 页表修改。[实测数据](evidence/launch-49/hardware.json)以原始 USB 串口为准。下方 09406ad70f746669 是更早的离线版本。

- [实际启动](out/dfa2b4aabce4be5a/xnu.log#L177)完成 GMU 初始化和两次绘制。第 231 行八核就绪，第 556 行看门狗已打开，stage=6、last=0。第 677 行 A829 完成了显示缩放。没有全局 Metal 加速的证据。
- [首帧](out/dfa2b4aabce4be5a/xnu.log#L677)耗时 532.862 ms，其中 GPU 提交至返回 2.701 ms，最后的读取、写屏及屏障等共 516.611 ms，占 96.95%。第 16 帧总耗时 546.226 ms。T180 至 T200 内核时钟经过 20.004 秒，完成帧 7 到 42，约 1.75 帧/秒。只采到一次面板计数，屏幕刷新率未知。
- [首次 SpringBoard 异常](out/dfa2b4aabce4be5a/xnu.log#L1107)为向可变集合添加 nil。PID 317 随后启动。第 16 次抬手已有 313 次 HID 入队，未能证明界面响应。
- [第 55 帧](out/dfa2b4aabce4be5a/xnu.log#L1249)已退队。第 56、57 次交换被拒，随后显示收到 powerstate 0。reason 2 只定位到图层和表面筛选，尺寸字段还没采，不能据此认定空帧。第 46 轮相同顺序[曾恢复显示请求](out/a6a9f60bcdbb07eb/xnu.log#L1611)。本轮 T300 停止采样前没有新的提交，B0、S55、R55、X0。Mac 此后仍收到 [8/8 应答](out/dfa2b4aabce4be5a/live.log#L2733)，09:57:55 JST 最后一次比请求息屏晚 11 分 18 秒。串口以 time-limit 结束，未收到内核 panic。界面冻结和整机失去调度要分开判定。
- 用户观察到 iOS 电量很低、回 ColorOS 正常。本版只有 PMGR 适配，未接入一加电量计。不能从状态栏推断真实电量、充电状态或触发息屏的原因。

## 更早的 49 轮离线版本

第 49 轮在 Mac 上执行了候选镜像 09406ad70f746669 的 XNU 和 AppleARMWatchdogTimer，走过了第 48 轮提前返回的位置。模拟在首次收到服务注册回执时结束。没有连接手机或发起引导。

[内核控制台](evidence/smp-run-49/full/09406ad70f746669/smp-selfipi-console.log)第 55、59 行确认 D74OS 根卷挂载完成、三卷发布成功。第 71 至 84 行记录 all-ready=1 count=8、stage=4、registered=1000001a3、requested=0、opens=0。此处尚未运行用户态 watchdogd，last=e00002d8 是初始化值。第 82 行中的 panic flow Config Engine Trigger NOT found 在注册前输出，随后服务启动成功。实际打开设备仍要看同一服务 ID、stage=6、opens 和 last。没有桌面、触控或帧率结论。

[副核日志](evidence/smp-run-49/selfipi.log)和[延迟启动日志](evidence/smp-run-49/mixed.log)分别记录了先上线和部分晚到两种顺序。第二种顺序只让 CPU1、3、4 先到 step=7，其他四颗在 start_cpu 入口暂停。七个辅助线程都已运行时，XNU 进入等待，完成标志仍为 0。按 CPU7、6、5、2 的顺序恢复后才变为 1。两种顺序各调用一次 ml_cpu_init_completed。真机上各核实际到达顺序未知。

[执行记录](evidence/smp-run-49/summary.json)复用了 DarwinEnter 输入。Unicorn 在相同 RAM 上轮换不同 CPU 的上下文，使用设备树的八个 affinity 和 0x40000 步长，模拟 PSCI、GIC 和时钟。副核进入启动路径并处理各自的 SPI 后停在空闲入口，后续只有 CPU0 继续收定时器中断。本次没有覆盖持续跨核调度和真实并发时序。[另行跑的 21 个主机用例](evidence/smp-run-49/watch.json)使用模拟的 IOKit 和回调，覆盖加载、等待、发布、拒绝和打开分支。先期 initial 和 walk 日志反映主机观察器的数据段重定位错误，relocated 是有时间限制的定位记录。请以上述 selfipi 和 mixed 为准。

[独立 GMU 页表测试](evidence/smp-run-49/gmu-layout.json)用镜像同源的 gen80900_gmu.bin、归档解析器和 ArmSmmu4K 构表器，物理地址由主机分配模型指定。0x300000 起的 type 1 预留范围止于 0x32cb60，不含末地址。原布局把其中 4096 字节用于热启动，另有 7008 字节未映射。[构建适配](../../port-full74/device/scripts/plr_a829.py)按该固件摘要将预留长度改为 0x2d000，热启动页移至 0x32d000，同时输出已有的 S9 FSR 读数。调整后 12 项预留检查未发现空洞或冲突，页表占用仍为 8 页。[arm64e 增量编译](evidence/smp-run-49/compile-gmu.json)通过，19 个导出和 49 个导入符号集合保持一致，编译器报告 15 条警告。补丁仅接入后续构建，尚未重打包。第 49 轮原镜像仍在暂存位。

本次内核模拟把 GPU 时钟建模为关闭，走 S0 退出分支。第 48 轮真机走到 S9 才超时，初始化后故障寄存器当时没有打印。页表差异对超时的因果关系仍待确认。新构建需对照 S8 与 S9 的 FSR、初始化值和后续 HFI 结果。

从项目根目录可用以下命令复现。依赖本地第 49 轮匹配的符号、模拟库、原卷和 CPU_ON 快照。PLR_CASE 用于另存输出。

    PLR_CASE=review work/venv/bin/python -B work/full74/evidence/smp-run-49/cpu.py --timer --resume
    PLR_CASE=review-mixed work/venv/bin/python -B work/full74/evidence/smp-run-49/cpu.py --timer --resume --mixed --online
