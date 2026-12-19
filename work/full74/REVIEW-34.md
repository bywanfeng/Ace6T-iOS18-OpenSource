# 第 34 轮 · 一加真机显示苹果标志

2026 年 12 月 18 日，PLR110 16 GB 临时引导 [D74AP 22G100 · d9b314e040df5f5d](out/d9b314e040df5f5d/boot.json)。用户在一加屏幕上看到苹果标志。设备日志首次记录了两次换帧和两次完成，未确认 SpringBoard 桌面。保留[原始镜像](out/d9b314e040df5f5d/boot.img)、[Mac 时间线](out/d9b314e040df5f5d/live.log)与 [XNU 原始输出](out/d9b314e040df5f5d/xnu.log)供后续对照。

[第 34 轮实机照片](out/d9b314e040df5f5d/analysis/apple-logo.jpg)中，一加屏幕显示白色苹果标志，后方 Mac 日志包含 10:23:31 的首次帧复制、10:23:33 的 SpringBoard 退出和 10:23:37 的 disk3 错误。红米水印为 09:28，Mac 采用东京时间。原图按字节保存，未裁剪。

## 实机时间线

时间取 Mac 接收时钟 JST。串口缓冲会使相邻事件集中到达。

| 时间 | 观察 |
|---|---|
| 10:20:14 | [38 段、8,262 块及三卷校验通过](out/d9b314e040df5f5d/transfer-summary.json)，8,659,980,407 字节，357.919 秒。 |
| 10:20:59 | [根卷验证及 WDT 初始化](out/d9b314e040df5f5d/xnu.log#L175)记录 APFS auth=80、项目本地 VerifiedRoot=0。首核注册值为 1，原厂看门狗服务注册成功。 |
| 10:22:18 | [PID 26 执行 SpringBoard](out/d9b314e040df5f5d/xnu.log#L415)，随后 runningboardd 和 backboardd 都执行了。 |
| 10:22:40 | [类型 1 打开原厂看门狗服务](out/d9b314e040df5f5d/xnu.log#L426)，注册与请求 ID 同为 0x10000019e。stage=6、mac=0、opens=1、last=0。第 32 轮的打开权限问题本轮已通过。后续喂狗稳定性仍需观察。 |
| 10:23:31 | [首次复制 14,427,360 字节并完成显示队列处理](out/d9b314e040df5f5d/xnu.log#L510)。默认临时表面释放后有一条未找到默认表面的提示。launchd 随后报告早期启动完成。 |
| 10:23:33 | [SpringBoard PID 26 收到 SIGKILL](out/d9b314e040df5f5d/xnu.log#L527)。显示记录为 swap=2、ok=2、cpu=2、retire=2、fail=0。系统约 43 毫秒后重新执行 SpringBoard，PID 207。 |
| 10:23:37 | [disk3 请求启动失败并返回 no space for data](out/d9b314e040df5f5d/xnu.log#L534)。这条错误比 PID 26 退出晚约 3.8 秒，不能据此判定终止原因。 |

触控仍报告 [no SPI lease](out/d9b314e040df5f5d/xnu.log#L221)。最后一条为 10:23:41 的 nearbyd 信息。10:31:09 [串口断开](out/d9b314e040df5f5d/xnu-usb.json)，共 537 行、39,053 字节。未见 panic 或重启回执，断开原因和恢复结果未知。

[第 35 轮 4045aa59611fb99e](out/4045aa59611fb99e/boot.json)已临时引导一次，[fastboot 发送和 Booting 均返回 OKAY](out/4045aa59611fb99e/worker-once.log#L2)。它取代了[未发送的 512 MiB 版](out/49ba58b98c8cff03/boot.json)，保留 Data 统计、拒绝记录和 SIGKILL 记录。

## 两个独立问题

1. [SpringBoard 栈](out/d9b314e040df5f5d/xnu.log#L528)用 [22G100 缓存索引](evidence/init-173749/cache22.py)减去 0xe454000 的滑移量，显示 Foundation 发起同步 XPC 调用，线程在等待 Mach 消息。栈未提供通信对端和终止请求来源。下一轮只对发给 SpringBoard 的 SIGKILL 记录当时进程上下文和系统给出的原因编号。
2. [Data 设备](out/d9b314e040df5f5d/xnu.log#L200)向 APFS 提供 2 GiB 逻辑地址空间。[本轮实际预留](out/d9b314e040df5f5d/source/volatile/PlrLease.hpp#L98)只有 256 MiB。[IOBlockStorageDriver](../root-src/IOStorageFamily/IOBlockStorageDriver.cpp#L1178)直接接收设备的写入返回值。[内存盘](out/d9b314e040df5f5d/source/volatile/PlrVolatileCore.hpp#L97)为新页预留空间不足时返回 NoSpace，再由[设备接口](out/d9b314e040df5f5d/source/volatile/PlrVolatileData.cpp#L30)转换成 kIOReturnNoSpace。此处不使用 ColorOS 数据分区。

## 第 35 轮内存分配

[固件内存池](out/d9b314e040df5f5d/live.log#L10)有 12.5 GiB，[XNU 窗口](out/d9b314e040df5f5d/live.log#L331)占 4 GiB。按[三卷内存布局](../island/memory.json)，扣去只读镜像、映射表、预留区和 XNU，池内剩余约 185 MiB。保留物理边界，临时 Data 的逻辑容量仍为 2 GiB。

[内存盘](../island/driver/PlrVolatileCore.hpp#L163)将可驻留的数据页上限提高至 1 GiB。原 256 MiB 预留区中，512 KiB 放置索引，255.5 MiB 优先供数据页使用。其后每次按需申请 16 KiB，写满时额外使用 XNU 内存约 768.5 MiB。实际可写量仍受实时可分配内存限制。

在本目录执行 `bash evidence/data-34/run.sh --boot`，使用相同的 D74AP Data 种子。[Mac 实测](evidence/data-34/boot-1g.log)写入并逐字节读回 1,024 MiB，下一笔触发容量上限，中途模拟分配失败时释放本次新增内存。另有[前两版读回记录](evidence/data-34/result.log)。下次真机检查 `PLR Data RAM` 的 pinned=261632 KiB 和 cap=1048576 KiB，并关注写入返回值和 SpringBoard 的退出原因。
