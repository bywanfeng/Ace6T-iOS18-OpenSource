# 4CA4 临时引导交接

工作区是 ~/Documents/Ace6T-iOS18/work/full74。第 24 轮 4ca448904667cc01 已通过 fastboot boot 提交一次，不得重发。仅允许临时引导，不刷写、不擦除、不切槽。上轮实测见 [12:28:17](REVIEW-122817.md)。

[本轮实时记录](out/4ca448904667cc01/live.log)中 volume_receiver 和 receiver_digest_check 为 true 表示手机已实收、校验整卷。若缺失，以 [USB 双端记录](out/4ca448904667cc01/usb-transfer.jsonl)中 end_receipt 的 PLR18END 为准。USB 断开后 XNU 画面需要用户提供照片。收到用户相机六位时间后用 photo.py 精确读取红米指定照片。

通过 macOS launchd 启动的本次只读观察器仅在收卷后核对 ColorOS，最长 15 分钟，退出后不重启。[任务日志](out/4ca448904667cc01/worker-observe.log)和同目录 observed-return.json、observed-unlock.json 记录结果。若主会话在返回前中断，接回原用户会话后确认原进程已退出且原机 USB ADB 在线，再执行下列命令补记恢复结果。未连接时不重启手机。

```sh
cd ~/Documents/Ace6T-iOS18/work/full74
python3 -B recovered.py 4ca448904667cc01
```

下一次经用户授权的临时引导可用 independent.py --once 加新镜像的完整编号，由当前登录会话的 launchd 独立执行。没有常驻服务、开机启动或失败自动重试。只读检查已经通过，正式传输独立性仍待实测。当前 4CA4 是旧方式启动，收到完整回执前不可退出客户端。

下一版编辑了 PlrDisplayOwner.cpp，加入单缓冲 CPU 提交。由 IOBSD 匹配，限定原分辨率、物理区间和 BGRA，保持现有显示器专属路径。仅在首个待复制帧交接时暂停文字控制台。此路径的完成指同步内存复制，不能当面板的硬件刷新回执。未收到桌面照片及真实触控反馈前不作验收。

## 13:46:36 JST

4CA4 已于 13:46:35.774 JST 收到 PLR18END。双端日志逐块核对无误，38 段、8,262 块、8,659,980,407 字节，耗时 356.994 秒，[已存盘](out/4ca448904667cc01/transfer-summary.json)。已告知用户可以重启 ChatGPT。只读恢复观察进程 PID 10793 的父进程为 launchd，已记录收卷完毕。查看本轮 observed-return.json、observed-unlock.json 和用户指定照片后再判断 XNU 进展，不能从收卷成功推断开机。

[下一版直写 GOP 内核](evidence/gop-4ca4/candidate.json)已在传输期间增量构建通过，内核 SHA-256 以 1fb54f3c 开头，未重打 FAT 或更改 out/pending。4CA4 的实发内核以 02e4adcd 开头。继续使用原工作区，根据本轮照片决定是否需要合并新的故障修复。

## 更新

4CA4 已恢复并解锁，[12:47:25 复盘](REVIEW-124725.md)记录故障和修复。最新实发编号为 [3db8c15fd4a69f84](out/3db8c15fd4a69f84/live.log)，由独立工作进程负责，不能重新提交。以该目录的 worker-once.json、roundtrip 记录、transfer-summary.json 和同轮照片判断结果。
