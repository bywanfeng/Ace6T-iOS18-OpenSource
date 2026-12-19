# 第 46 轮，一加 Ace 6T 说了声 Hello

**北京时间 2026 年 12 月 19 日 01:59**

这一次，我们在一加 Ace 6T（PLR110，16 GB）上用 UniXNU 和 RAM OS 方案临时原生启动了 iOS 18.6.2（D74AP，22G100）。屏幕中央的 Hello 开始切换语言，旁边的 Mac 收到了 SpringBoard 的应答。

> 坚持会使我们成功的。
>
> —— 项目开始时，机主写下的话

![一加 Ace 6T 显示 Hello，旁边的 Mac 正在接收 XNU 日志](evidence/hello-46/first-hello.jpg)

## 照片与日志

下表按北京时间记录 Mac 收到消息的时刻。原始日志使用日本时间，换算时减一小时。01:59 是本项目首次记录到设置向导启动的分钟。照片里还能读到下一分钟的日志。

| 北京时间 | 第 46 轮记录 |
| --- | --- |
| 01:59:25.812 | [设置向导开始运行](out/a6a9f60bcdbb07eb/live.log#L1737)，`PLR exec 290 Setup` |
| 01:59:33.994 | [SpringBoard 首次成功回应看门狗](out/a6a9f60bcdbb07eb/live.log#L1745) |
| 02:00:14.722 | [照片右侧的 T220](out/a6a9f60bcdbb07eb/live.log#L1869)，已完成 34 帧 |
| 02:00:18.687 | [照片右侧的双指报告](out/a6a9f60bcdbb07eb/live.log#L1874)，`contacts=2` |

本次到达 Hello 欢迎页，画面提示按下主屏幕按钮，上滑尚未进入语言选择。触控交互、后续崩溃和休眠问题见[本轮复盘](REVIEW-46.md)。

[现场原图](evidence/hello-46/first-hello.jpg) · [实发镜像清单](out/a6a9f60bcdbb07eb/boot.json) · [完整主机日志](out/a6a9f60bcdbb07eb/live.log) · [内核原始日志](out/a6a9f60bcdbb07eb/xnu.log)

## 存档校验

| 第 46 轮材料 | SHA-256 |
| --- | --- |
| 现场原图 | `83a64f92c1bcdd85c83dafb52c4d7ef93dcfc7ae4725c74fa36607b207117a7e` |
| 启动镜像（来自实发清单） | `ea9532f44081490f95070ab6b21bdecba09caa3d2c6818d27e853186e301a0f8` |
| 主机日志 | `98ad24be63a7e8f5172caf0e7f7a707665bd2e6f63ab95965e506647724e8e2d` |
| 内核日志 | `03b95456224dc77a94ca38da01735536c4e2465ed05ca3878ebbce240d165e71` |
