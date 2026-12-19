# 第 37 轮 · 苹果标志下方首次出现进度条

2026-12-18 JST · [7e8f9e773b703e3a](out/7e8f9e773b703e3a/boot.json) · [一次临时引导](out/7e8f9e773b703e3a/submitted.json)。机主看到进度条停在起点，七分钟后位置仍未变。没有收到桌面或触控成功的证据。

## 这轮走到了哪里

| Mac 时间 | 同轮证据 |
| --- | --- |
| 12:52:05 | [手机确认整卷摘要](out/7e8f9e773b703e3a/live.log#L593-L594)，38 段、8,262 块，共 8,659,980,407 字节。[SystemOS 和 Data 挂载及身份检查](out/7e8f9e773b703e3a/xnu.log#L197-L214)返回 0。 |
| 12:54:05 | [首次打开 AKS，MKB_INIT 结束，keybagd 请求以 0 退出](out/7e8f9e773b703e3a/xnu.log#L344-L359)。这轮不再出现前几轮的 FATAL KEYBAG ERROR。日志仍明确显示没有 Data Protection。 |
| 12:54:10–12:54:52 | [SpringBoard PID 26](out/7e8f9e773b703e3a/live.log#L1019)、[看门狗打开](out/7e8f9e773b703e3a/xnu.log#L465-L470)、[backboardd 60、lsd 105、datamigrator 107](out/7e8f9e773b703e3a/live.log#L1075-L1088)。没有记录到 PreBoard、SpringBoard 终止或重启。 |
| 12:55:29–12:55:31 | [首次拷帧成功并退队，launchd 报告早期引导完成，迁移包装进程 218 启动](out/7e8f9e773b703e3a/live.log#L1133-L1148)。日志没有指出具体插件。 |
| 12:55:46–12:55:48 | [T180 仍有心跳，最后一行记录了 fmflocatord 调低优先级](out/7e8f9e773b703e3a/live.log#L1160-L1162)。[同类记录](out/7e8f9e773b703e3a/xnu.log#L553-L566)后面仍有启动活动。没有收到 panic、MACH Reboot 或 Data 拒写。 |
| 12:59:43–13:05:27 | 一次 [USB 端点 0 状态读取超时](out/7e8f9e773b703e3a/analysis/ep0-status.jsonl)。[断开前](out/7e8f9e773b703e3a/xnu-usb.json)共收到 40,659 字节、566 行，末条文字至断开约 579 秒。断开原因及是否回到原系统无法从本轮串口确认。 |

第 37 轮的 [plr_idle_frame](out/7e8f9e773b703e3a/source/device/package/PlrDisplay.cpp#L22-L25) 在拷贝期间返回 0。首帧成功后四次采样都报 F0，旧计数无法区分持续绘制与同一帧未完成。手机端最后一次 USB 轮询正常，不代表此后内核或主机仍能通信。触控仍报 [no SPI lease](out/7e8f9e773b703e3a/xnu.log#L223)。

## 社区的结果如何影响下一轮

- [Trogdor k47–49](https://github.com/chiba233/Trogdor-ipadOS/blob/main/docs/hardware-tests.md#主屏幕k47k48) 接入开发用密钥状态后，首个 SpringBoard 存活，随后进度条持续约 56 分钟。下一轮让 Data 上的系统版本与当前构建一致后看到了主屏幕。其系统版本、持久化 Data 和其他设置均不同，不能据此认定本机也卡在同一个插件。
- [UniXNU 种子生成器](https://github.com/UniXNU/UniXNU/blob/main/scripts/make-data-seed.py#L86-L87) 中的迁移配置可单独用于本次同版本空白卷。[本机模板](../../packages/d74ap/data/template.json) 有 mobile 偏好目录，没有迁移偏好或待处理哨兵。[模板来源和摘要](../island/data.json)与 D74AP 22G100 对应。下一轮只新增版本偏好，保留设置向导、看门狗、服务策略和已有文件。
- [一加 Aston](https://github.com/UniXNU/UniXNU/blob/main/docs/devices/aston.md#L259) 和 [Nuwa](https://github.com/pubglite55/UniXNU-nuwa/blob/a-track-ios18/unixnu-patches/0002-make-data-seed-first-boot-migration.patch) 记录了省略首次迁移可能造成的应用注册与容器缺失。此次试验只检验能否越过进度条。即使进入桌面也不能据此判定系统应用可用。
- [Raphael 实测](https://github.com/UniXNU/UniXNU/blob/main/docs/devices/raphael-guowenye.md#L551-L555) 曾见迁移插件等待 CoreLocation，另有 CommCenter 看门狗超时。本机没有相同等待栈或 panic。保留两项服务，记录其执行和退出。

13:59:12 JST 在提交第 38 轮前，通过[同机有线 ADB](out/7e8f9e773b703e3a/analysis/observed-coloros.json)确认 PLR110 已回到原 ColorOS 版本，系统启动完成。未重新查询槽位或检查用户文件。
