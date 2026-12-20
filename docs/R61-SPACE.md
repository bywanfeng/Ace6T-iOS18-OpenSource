# R61 Data 卷空间和桌面退出时间

**一次启动有两种容量限制。** Data 的逻辑容器为 2 GiB，RAM 块设备最多保留 1 GiB 数据页。APFS 可以还有可用块，而块设备已经无法为新的非零页分配内存。反过来，文件系统可能先拒绝写入。两组读数各自保留时间，不能相加，也不能互相推算。

本轮通过主机合成回放、阻塞测试和 iOS 链接。**还没有同编号设备上的空间曲线、阻塞耗时或桌面稳定性证据。** [R59 两段采集](R59-DEVICE.md)中的校验错误和空间不足有先后之分。当时缺少这组空间读数，无法回填。

## 日志从哪里来

[本地采集入口](../port-full74/device/package/PlrTestLog.inc)仅在 iOS 本地诊断版开流成功后调用[空间采样器](../port-full74/device/package/PlrDataSpace.h)。它给单独的 utility 串行队列安排一次延时工作。首次约 5 秒后执行，以后在上次完成记录输出后再等 60 秒。没有追赶过期定时点的循环。每次只调用一次 `statfs("/private/var", …)`。不扫描目录，不读取用户文件或输出挂载来源、卷标识。

慢查询只占用本次工作，开始和完成记录异步送往原有串行输出队列。若调用一直没有返回，仍能通过原来的心跳观察未完成状态，采集端不会等待它退出或再安排同类调用。若系统整体停止调度或控制台阻塞，需另看心跳、接收间隔和 USB 丢失计数。

| 外层记录 | 含义 |
|---|---|
| `PLR fswatch v1` | 每次开流的采样器状态。active=0 表示队列未建立。 |
| `PLR fsbegin v1` | n 是本进程内的序号，us 是查询前的设备单调微秒。 |
| `PLR fsstat v1` | 与开始记录按 n 和 us 配对。took_us 是查询和本地检查的耗时。size 为每块字节数，blocks、free 和 avail 分别对应总块数、空闲块数和非特权调用者可用块数。 |
| `PLR ramwatch v1` | [块设备采样](R60-RAM.md)，与文件系统采样独立。ok=0 时没有有效驻留统计。 |

只接受挂载点恰为 `/private/var`、类型为 APFS、有 NODEV 和 NOSUID 且可写的非根、非 union 卷。规则对应[本板挂载补丁](../port-full74/device/patches/xnu/plr-mount-group.patch)，设备身份由内核在挂载时核验。块大小必须为 512 至 65536 字节之间的二次幂，报告总容量须大于零且不超过本板容器。可用块数不能超过空闲块数，空闲块数不能超过总数。

`reason` 为 0 表示检查通过。1 表示系统调用失败，`error` 保留 errno。2、3、4、5 依次对应挂载路径或类型不符、挂载标志不符、容量字段无效和时钟回退。失败记录中的容量占位值不参加统计。查询本身的 errno 与磁盘诊断行分开处理。

## 如何查看

仅查看日后另行批准并生成的同一启动编号的本地采集。第一条读临时状态，第二条在接收结束后重新校验原始字节、分块时间索引、提交回执和镜像。

```sh
python3 -B tools/check-plr-ui.py "$BOOT_ID" --live
python3 -B tools/check-plr-ui.py "$BOOT_ID"
```

- 在 `health.device_observations.data_space` 看最新一次 `latest`、本轮开流最后成功值 `last_valid_in_epoch`、最低可用空间 `minimum_available_sample` 和未完成的 `pending`。流重启会清空当前值。最大查询耗时为 `max_statfs_us`。
- `used_pct` 按已用块占总块数计算。可用率 `avail_pct` 用 avail 计算，两者之和可能小于 100%。相邻、同代且块大小和总容量不变的成功样本提供可用字节变化 `delta_avail_bytes`、使用率百分点变化 `delta_used_pp` 和两次起点间隔 `interval_us`。
- 在 `health.device_observations.ram.backing` 看驻留率和未使用的驻留预算。可复用页、空闲组和内存分配失败另见 `ram.latest` 和 `ram.failure_reports`。预算差额无法保证同样大小的写入必然成功。
- 测试预警阈值由本轮选定。APFS 可用块占比不超过 10% 时提示 `data_space_low`，不超过 2% 时升级为 `data_space_critical`。同轮有效 RAM 样本的驻留率达到 90% 时单独提示 `ram_resident_high`。这些阈值只用于提早观察。
- 开始后至少 10 秒仍无匹配完成记录时提示 `data_space_pending`。约 100 秒未见新记录提示 `data_space_stale`。时长依赖设备日志中的单调时钟继续推进，心跳中断时不能据此排除故障。另查 `gaps`、`outcomes`、`data_space_failed` 和 `data_space_incomplete`。
- [附加包验证](../port-full74/device/scripts/plr_addon_verify.py)核对签名程序的三种 v1 标记、构建清单和 `gpuaddon_checks.data_space_v1`。[主机](../work/full74/plrspace.py)对照该字段检查版本与启动标记。旧包缺声明也缺记录时保持兼容。诊断消息正文仍原样保存在本机。

## 判断哪件事先出现

`data_space.first` 和 `last` 保留采样、校验异常、错误 92、空间不足 28 或 ENOSPC、SpringBoard 退出请求与执行的首末记录。`exit_requests_around_first` 把每类首条诊断前后的退出请求分开计数。只识别独立的外层记录，磁盘诊断按本板现有 disk3 和 disk3s1 格式匹配。一次事务重试可对应多条错误行。未看到对应诊断时，不能把退出归入某次空间故障。

最终报告的 `data_space_history` 保存首条及最近 1023 条查询，另存首条及最近 127 条桌面进程记录，超出数量显示在 `omitted`。同一次退出后首个执行记录给出 `preceding_exit_order` 和可用时的 `after_exit_rx_us`。这只说明相邻的请求与执行，不能证明桌面已经恢复。

`order` 是选中记录的接收顺序。`line` 是主采集的原始行号。`rx_us` 相对主采集第一行接收完成的主机单调时刻。一次读到的多行可能同一时刻收到。设备 `us` 只用于该设备的采样耗时与间隔。错误和退出没有可直接对齐的设备时刻，不跨时钟相减。这里只接收[主采集回调](../tools/check-plr-session.py)，不合并续采和回放。主采集也可能有排队和迟到，记录先后不能证明因果关系。

## 离线复测

```sh
python3 -B tools/tests/r61/test-space.py
python3 -B tools/tests/r61/test-space.py --local --tsan
python3 -B tools/tests/r61/test-space-image.py "$BOOT_ID"
```

前两条只用合成数据。普通模式覆盖 1050 次采样、有界历史、7 字节分片、错误 92 和 28、桌面退出与重启、缺失和旧版兼容。本地模式另需 Nuwa 固定源码和 Xcode。它链接两种 arm64e 采集程序，并在真实 GCD 队列运行生成的采集代码，以模拟的文件系统调用和时钟跑 24 次读取。外部信号释放第一次挂起前，原文与心跳均能送出，没有第二次请求。ASan、UBSan 和 TSan 测试通过。120 秒耗时由模拟时钟产生。

最后一条只读取指定编号的离线镜像、FAT、信任缓存和归档源文件，核对与当前源码的对应关系。候选版源码变化后应对照相应归档复核。它不读取手机或历史日志，也不验证真机挂载结果。
