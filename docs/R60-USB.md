# R60 USB 日志与丢失判读

## 数据路径

本地测试镜像由 `PlrTestLog.inc` 订阅 LoggingSupport 回调。42 个已知进程使用短编号，其余来源由第 43 通道携带进程名。事件类型、线程号、设备时钟与回调时间分别记录。格式化失败仍发带编号的元数据，`end=2` 表示没有可用正文。512 项队列满时等待，可能给上游带来压力。分帧后的 `FXUI v2` 与内核日志共用控制台。

`PlrUsbLog.c` 用非阻塞生产者写入 CPU 环形队列，初始 16 KiB，工作线程尝试扩到 1 MiB。控制器每轮最多取 4096 字节原文，放入 16 KiB DWC3 发送队列，经 CDC 到主机。轮询目标间隔 1 或 4 毫秒。丢失和压力通知只在换行边界、发送空间足够时由控制器直接排入。没有换行、持续无空间或断开都可能延后或阻止通知。

`xnuusb.py` 按主机清单和启动参数选择采集模式。`plr-local-ui-v1` 原样保存主机实际收到的 CDC 字节到 `xnu.log`，另记 `xnu-rx.jsonl` 分段索引和 `xnu-usb.json` 状态。默认时限 12 小时，本地模式上限 32 GiB，剩余磁盘空间不超过 2 GiB 时提前终止。普通 `plr-v1` 仍有脱敏与 64 MiB 限制。`live.log` 是派生视图。原文、派生视图和本地事件导出均应留在本机。

## 健康字段

| 字段 | 含义 |
| --- | --- |
| `last_usb_queue`、`usb_queue_reports`、`usb_peak_by_capacity` | `PLR usbq v1` 的最近采样、次数和分容量峰值。pending、peak、capacity 均为字节。达到半容量后首报，持续压力每 5 秒至多一次，降至四分之一及以下后按同一限频报一次恢复。 |
| `usb_lost_bytes_last_cumulative` | `QCOM USB LOSS` 累计字节。overflow 为队列容量或单次写入预算不足，contention 为生产者竞争，transport 为 DWC3 计丢。累计值变化时至多每秒一次。 |
| `last_flow`、`last_heartbeat` | blocked 为等待队列的次数，peak_us 为回调到写线程开始处理的最大耗时。另查 format_failed、write_errors 与 callbacks。 |
| `decoder`、`completed_sequence_gaps`、`incomplete_source_reports` | 分帧损坏、系统丢失事件、序号异常及源统计缺报。日志服务重开另看 stream_resets 和 current_epoch_uncertain。 |

主机哈希与分段索引只能验证已落盘字节的一致性。上游未交付的内容、队列满时的丢失、最后一次通知之后的断线均可能留下缺口。不同层的计数可能描述同一损失，不能直接相加。

## 在本机查看

下列命令在仓库根目录运行，仅读取已开始的同编号采集。若使用重新构建的镜像，先更换编号。它们不会启动手机或打开 USB。

```sh
id=5507add9753172cf
python3 -B tools/watch-ios-log.py --boot "$id"
```

默认从最近 80 条物理行开始跟随。查看器合并 FXUI 分片，保留未知来源，将控制字符转成可见转义。要从文件起点重放全部事件，使用 `--once`。如需原始字节，直接读 `xnu.log`，或用下一条命令对照原文件。原始字节可能含终端控制序列。

```sh
python3 -B tools/watch-ios-log.py --boot "$id" --once --raw | cmp - "work/full74/out/$id/xnu.log"
```

等采集结束再做字节比较。普通查看模式支持超长正文临时分段存放，`--grep` 是可选的本地筛选视图，对超长事件有长度限制。它们均不改写原始文件。采集中可另开终端执行第一条健康检查。后两条需要已结束的采集及可校验的接收记录。

```sh
work/venv/bin/python -B tools/check-plr-ui.py "$id" --live
work/venv/bin/python -B tools/check-plr-session.py "$id"
work/venv/bin/python -B tools/check-plr-ui.py "$id" --extract-local
```

最后一条在同一启动目录创建私有 `ui-events.local.jsonl`，保留格式化正文，拒绝覆盖同名文件。文件可能比原始采集大，需另外预留空间。心跳继续出现时仍要看当前开流代次是否有新回调和成功重组。切换 PID 或连续触摸期间，用 `active_slots`、`missing_after_touch`、`gpu_unresolved_status` 判断当前覆盖，`all_slots_ever` 只反映整段历史。

本机回归使用真实订阅回调和合成输入。820 条记录分成 1,053 帧，覆盖 42 个编号和一个额外来源。每次只送 7 个字节给实际接收器，核对收到的全部字节和索引。还覆盖单条超过 8 MiB 的正文、跨块中文、格式化失败、写端失败、整条丢失、进程重启、心跳空转和用户正文引用内核退出事件。系统已替换的 `<private>`、日志服务从未交付的事件和 R59 早已丢弃的原文都无法由主机还原。

## 主机压力回归

在仓库根目录执行以下测试。需要本地固定版 USB 源归档与既有 arm64e 编译树。临时目录内编译四个真实目标单元，ASan、UBSan 和 TSan 使用主机模型。未操作设备。

```sh
python3 -B tools/tests/r60/test-usb-log.py --objects --tsan
```

10 秒模型每 5 毫秒连续写 20 × 255 字节，共 2,000 轮，CPU 队列容量 1 MiB。观测截止时仍积压 1,044,480 字节。两种发送余量下都在排空前发出 5 条丢失通知和 2 条压力通知，合计 386 字节。

| 每轮模拟发送余量 | 无通知基准溢出 | 启用通知后溢出 | 新增溢出 |
| --- | --- | --- | --- |
| 4096 B | 963,520 B | 963,906 B | 386 B |
| 16384 B | 963,520 B | 963,520 B | 0 B |

测试逐字节比对已接纳数据，覆盖分割的 CRLF、无换行、队列回绕、无发送空间、并发写入和恢复。饱和时通知本身会占用带宽。上述数字不代表实机吞吐或实机丢失率。

使用现有 16 位小写十六进制归档号替换 `$BOOT_ID`。第一条只读采集中状态，第二条对终态归档做复核。两条命令均不打开设备端口。

```sh
python3 -B tools/check-plr-ui.py "$BOOT_ID" --live
python3 -B tools/check-plr-ui.py "$BOOT_ID"
```
