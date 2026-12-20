# R58 设备诊断日志边界

[用户态构建器](../port-full74/device/scripts/build-plr-userspace.py) 核对 Nuwa 的 `fuxi-logdump.m` 源文件摘要后，在内存中接入 [PlrLogPrivacy.h](../port-full74/device/package/PlrLogPrivacy.h)。上游文件保持原样。只输出配置内的进程名、受限 PID、相对时间和筛选后的消息。

- CommCenter、MobilePhone、callservicesd、WirelessRadioManagerd 的消息体只允许固定标签 `privacy=protected event=…`。标签来自文本分类，不能用作卡状态或通话成功的证据。四个进程合计每秒最多 4 行，计入原有 60 行总限额。
- 其他进程在截断输出前检查跨进程引用、号码、标识符、凭据、多行、超长和非 ASCII 消息。命中时只输出固定类别。常规 GPU、相机和电源错误仍能供排查。文本规则存在误判和漏判的可能，未经检查的日志仍应留在本机。
- [主机过滤器](../work/full74/plrlogprivacy.py) 在 [CDC 接收端](../work/full74/xnuusb.py) 写盘前合并分包。超过 4096 字节的行、断开时的未完成行、异常编码和可疑的续行会被等长覆盖。可保留固定 panic 标头、进程启动和 watchdog 事件。只放行格式完整的 `PLR MPSS v1` 诊断行，sample、result、items、state、restart 的上限分别为 9、15、31、143、1。
- `xnu.log`、`live.log` 的 XNU 部分及后续摘要共享过滤后的内容。主机不写原始流或原始流摘要。`xnu-usb.json` 的 bytes 和 sha256 对应实际存储内容，redacted_lines 只计主机再次处理的行数。`xnu-rx.jsonl` 仍按原始读取边界计时，记录对应字节写盘后才发布。异常只保留类型。

本次范围为新采集的 XNU CDC 和 FXLOG。未改写旧归档、独立固件与早期引导日志。另将 R56+ 已有 XNU 日志在内存中回放。固定格式的 CommCenter 看门狗成功 156 条、报错 3 条、backboardd 成功 155 条、GPU 方法错误 66 条均保留下来。仅用于检查观测能否保留。

## 复测

在项目根目录运行，测试只使用合成字符串、临时目录和替代串口。Python 用例需要本地只读 Nuwa 源码。

```sh
d=work/r58-scratch/privacy
mkdir -p "$d/tmp"
export TMPDIR="$PWD/$d/tmp"
xcrun clang -std=c11 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -fno-sanitize-recover=all -Iport-full74/device/package tools/tests/r58/test-privacy.c -o "$d/tmp/check-privacy"
"$d/tmp/check-privacy"
python3 -B tools/tests/r58/test-privacy.py
```

两项均通过。另用本机 iPhoneOS 18.5 SDK 单独链接了目标为 arm64e iOS 18.0 的日志程序。测试覆盖所有单一分包位置、逐字节输入、CRLF 边界、超长行、异常断开、容量上限、时间索引失败、二次视图和存储摘要。没有验证实机 LoggingSupport 或串口吞吐。
