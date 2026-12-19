# 第 33 轮 · 原厂看门狗服务与 USB 日志

[实机复盘](REVIEW-33.md)已记录。USB 内核日志实收 36,134 字节。看门狗服务在第一阶段返回，未进入权限检查。以下为构建时的说明。

2026-12-18 09:50 JST 合并构建 [5cd9948e26757565](out/5cd9948e26757565/boot.json)，已临时引导一次。[fastboot 回执](out/5cd9948e26757565/worker-once.log#L2)显示发送和 Booting 均为 OKAY。沿用完整 D74AP 22G100 三卷和显示触控路径。早先只调整 USB 的 6f05bfa72f62d76c 未实发，已由此版取代。

## 为什么改服务

[第 32 轮](REVIEW-081645.md)的注册 ID 与请求 ID 相同。内核在进入驱动前返回 `mac=1`，watchdogd 收到 `0xe00002e2`。原版 [watchdogd](evidence/watchdog-065801/watchdogd) 已有 `com.apple.private.iowatchdog.user-access` 和用户客户端授权，打开类型为 1。尚未定位具体拒绝规则。这轮检验原先自建的服务类型是否与系统策略不匹配。

- [板级适配](out/5cd9948e26757565/source/device/package/PlrWatchdog.cpp)向 D74AP 的 AppleARMWatchdogTimer 提供计时寄存器、内存和中断。原驱动负责创建看门狗服务和用户客户端。保留内核访问检查、客户端权限检查、超时和进程退出策略。
- 计数器布局参照 [Linux Apple WDT](https://github.com/torvalds/linux/blob/master/drivers/watchdog/apple_wdt.c#L16-L41)，并对照 [D74AP 驱动](evidence/watchdog-065801/wdt-named.txt)。计时依赖内核调度，无法保证整机卡死时复位。没有访问高通硬件看门狗。启动参数 `cpus=1` 与当前只启动首核的实现一致。
- [时钟校验](out/5cd9948e26757565/source/hid-data.patch)将 19.2 MHz × 625 的乘法提升为 64 位，避免 12,000,000,000 在 32 位中溢出。保留频率比较和失败分支。[链接校验](out/5cd9948e26757565/source/verify-collection.py#L98)核对了原版打开函数的指令结构和权限查询目标。[内核清单](out/5cd9948e26757565/source/collection.json)中未解析引用和桩函数均为 0。
- [USB EP0](out/5cd9948e26757565/source/device/package/PlrDwc3.patch)按本机固件顺序挂第一个 SETUP，在连续总线复位时保留仍有效的请求。验证依据是本轮 Mac 收到的 XNU 原始字节和驱动回读值。

## 实机判读

[PLR WDT 记录](out/5cd9948e26757565/source/device/patches/xnu/plr-service-exit.patch#L181)按实际返回值计数。先核对非零的 registered 和 requested 相同，再看下列结果。

| 读数 | 含义 |
|---|---|
| stage 小于 4 | 先看平台、计时器和原驱动启动 |
| stage=4 | 原驱动已启动，尚未观测到匹配的打开请求 |
| stage=5 且 mac 非零 | 内核访问策略仍拒绝请求，last 的初值 e00002d8 不代表驱动报错 |
| stage=5 且 mac=0 | 权限预检已通过，结合 last 与用户态返回值定位打开失败点 |
| stage=6、mac=0、opens 大于 0、last=0 | 观察到成功打开。另看后续喂狗、SpringBoard 退出记录和实际画面 |

若 USB 未枚举，保留最后一屏的 PLR WDT、PLR USB、PLR FB 与 panic。三卷回执、内核日志、开屏、触控和返回 ColorOS 分别记录。
