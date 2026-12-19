# 第 33 轮 · USB 回传成功，看门狗服务没有注册

实发 [5cd9948e26757565](out/5cd9948e26757565/boot.json)。[原始内核日志](out/5cd9948e26757565/xnu.log)从 ARM 内核入口一直记录到重启倒计时。以下为 2026 年 12 月 18 日 Mac 收到日志的时间，含串口建立后的补传。

| 东京时间 | 实机证据 |
|---|---|
| 10:02:48 | [手机回执](out/5cd9948e26757565/live.log#L594)确认三卷校验完成。[双端记录](out/5cd9948e26757565/transfer-summary.json)核对 38 段、8,262 块、8,659,980,407 字节。 |
| 10:03:16 | [PLR110XNU 串口](out/5cd9948e26757565/xnu-usb.json)建立，本轮实收 36,134 字节。最终 [USB 状态](out/5cd9948e26757565/xnu.log#L567)为 host=1、err=0、q=0。 |
| 10:04:51 | [PID 26 执行 SpringBoard](out/5cd9948e26757565/xnu.log#L410)，随后 runningboardd 和 backboardd 启动。显示服务打开 4 次，换帧 0 次。[触控未获得 SPI 总线](out/5cd9948e26757565/xnu.log#L216)。没有桌面画面证据。 |
| 10:04:57 | [PID 51 watchdogd](out/5cd9948e26757565/xnu.log#L430) 触发 SIGTRAP。 |
| 10:05:38 | [PID 152 watchdogd 退出引发 panic](out/5cd9948e26757565/xnu.log#L459)。实发内核 PC `0xfffffff00c0e6af4` 对应 `_proc_prepareexit.cold.3`。 |
| 10:07:38 | [120 秒倒计时结束时 USB 断开](out/5cd9948e26757565/live.log#L1160)。随后 Mac 重新识别到同一台 PLR110 的有线 ADB。没有核查槽位和解锁状态。 |

## 为什么不能判定权限通过

[停机摘要](out/5cd9948e26757565/xnu.log#L563)为 `stage=1 ticks=0 opens=0 mac=-1 registered=0 requested=0`。驱动已列在[加载清单](out/5cd9948e26757565/xnu.log#L543)中，板级代码没有走到发布服务。第一处 PC 减基址为 `0x10012d0f0 - 0x100121000 = 0xc0f0`，对应原程序[查找服务失败](evidence/watchdog-065801/watchdogd.dis#L11355)。上一轮的 `0xc0d4` 才是打开失败。这里 `mac=-1` 和 `last=e00002d8` 仍是初始值，不能推断已取得权限。

## 启动次序

[实发镜像的调用顺序](out/5cd9948e26757565/source/device/patches/xnu/plr-live-log.patch#L3)是 PMGR、WDT、USB。启动记录中 [PMGR 和 USB](out/5cd9948e26757565/xnu.log#L99) 均早于[首核中断控制器注册](out/5cd9948e26757565/xnu.log#L116)。[ArmCpu](../xnu-build/source/ArmCpu/ArmCpu.cpp#L629) 先注册控制器，再注册处理器，最后才把 `armcpu_registered` 置为 1。[第 33 轮的检查](out/5cd9948e26757565/source/device/package/PlrWatchdog.cpp#L143)只执行一次，此时条件尚不满足。本轮没有单独打印加载返回值，不能排除更早的返回。

将看门狗初始化移到根卷验证之后、创建 PID 1 之前，保留 PMGR、USB 时机和全部就绪与权限检查。在初始化时打印驱动加载结果、平台与资源是否可用、首核注册和拓扑计数。下轮先看 `PLR WDT init` 和服务注册，再看同一服务 `stage=6 mac=0 opens>0 last=0`。成功打开后仍须观察后续喂狗和桌面出帧。

[第 34 轮候选 d9b314e040df5f5d](out/d9b314e040df5f5d/boot.json)已临时引导一次，[fastboot 发送和 Booting 均返回 OKAY](out/d9b314e040df5f5d/worker-once.log#L2)。[两份镜像中 bsd_init 的调用位置](out/5cd9948e26757565/analysis/watchdog-order.json)确认新版只将看门狗调用移动到 siginit 和 bsd_utaskbootstrap 之间。[启动记录代码](out/d9b314e040df5f5d/source/device/package/PlrWatchdog.cpp#L143)保留原有检查。
