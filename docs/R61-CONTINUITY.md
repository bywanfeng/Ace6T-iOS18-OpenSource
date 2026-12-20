# R61 本地日志接收与中断核对

本页记录本地诊断版的主机接收流程。[设备端空间观察](R61-SPACE.md)和[卡顿定位](R60-LAG.md)另列。只读分析不改变接收文件或补造缺失内容。

## 接收与预警

本地全量模式仍按原字节写入 `xnu.log`。默认 12 小时、32 GiB 原始日志、2 GiB 磁盘保留量。已有接收文件或旧回执时，在发现设备前拒绝重用目录。保留同轮早期 `live.log`。旧版 64 MiB 模式的通知和过滤策略不变。

接收期间查看 `xnu-usb.json`。各阶段继续写回执，读取期间约每 3 秒更新。同步生成启动摘要的回调延至接收结束，避免慢回调拖住下一次读取。进度写入失败后继续保存原始字节，后续成功的回执会标记 `progress_write_failure`。磁盘写入仍可能阻塞，最后一次回执也可能写失败。

`ui_health` 按近 60 秒的原始日志、时间索引和可读日志合计增长量估算 `estimated_disk_s`。满 10 秒后，预计磁盘先于时间或原始字节上限耗尽时报告 `disk_before_capture_limit`。保留量以上仅剩 256 MiB 或更少时报告 `disk_reserve_near`。合成短消息在 64 KiB 和 512 B 分块下，三份文件占原文约 3.09 倍和 3.29 倍。估值随消息和读块变化，未计临时文件与其他程序的未来写入。

## 无帧与空心跳

[实时观察](../work/full74/plrui.py)和[结束汇总](../tools/check-plr-ui.py)分别用主机 RX 单调时间、设备开机时间判断心跳是否超过 75 秒。设备时间还可由有效的 RAM 计时、空间采样、主线程观察和呈现记录推进。两个时钟各自做差。同一输入时间和 HID 序号下的多次无帧观察只占一项，保留最大已观测等待和恢复时刻。最慢的 16 项只用于定位，不能当作全部事件的分位数。

开流后观察器已创建但 10 秒内没有发起首个空间查询会有单独提示。空间状态中的 has_valid_sample_in_epoch 表示当前流周期内至少收到过一次有效样本。最终接收时间只能计算到最后一条完整记录，末尾全静默需在采集中查看。设备系统自身没有提供的正文、已经丢失的 USB 字节和旧包已遮盖的内容无法恢复。

## 核对异常中断

先确认采集进程已经停止。仅对仍有本地 `receiving` 或 `collector-error` 检查点的目录运行。正常终态沿用 `tools/check-plr-session.py`。

```sh
python3 -B tools/check-plr-prefix.py "work/full74/out/$BOOT_ID"
```

只读工具逐段核对时间索引及检查点 SHA-256。只有 `checkpoint_bytes` 有原回执摘要。`contiguous_timed_bytes` 可以更长，超出检查点的内容仅有连续索引。`unindexed_tail_bytes` 是余下的原始字节。工具拒绝校验失败和读取中发生的文件变化，不补写回执、不续传、不确认镜像身份或硬件通过。

## 离线回归

所有用例使用合成普通文件。`--local` 另跑 12 小时虚拟时钟，不需要实机或历史镜像。

```sh
python3 -B tools/tests/r61/test-continuity.py
python3 -B tools/tests/r61/test-stall-health.py
python3 -B tools/tests/r61/test-continuity.py --local
python3 -B tools/tests/r60/test-live.py
python3 -B tools/tests/r60/test-session.py
```
