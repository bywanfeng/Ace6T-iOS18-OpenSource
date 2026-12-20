# R58 RMTFS 内存存储模型

[PlrRmtfsRam.hpp](../port-full74/device/package/PlrRmtfsRam.hpp) 在调用方提供的内存内验证只读基线和限额写时复制。它没有注册 RMTFS 服务，也没有连接手机、分区、固件或物理地址。全部测试使用合成数据。

## 路径和板级证据

消息路径和候选标签参考 [linux-msm/rmtfs 的存储语义](https://github.com/linux-msm/rmtfs/blob/master/storage.c)，传输采用其 [512 字节扇区](https://github.com/linux-msm/rmtfs/blob/master/rmtfs.h) 和 [向量表示的多扇区读写](https://github.com/linux-msm/rmtfs/blob/master/rmtfs.c)。本实现独立编写，不提供真实块设备后端。

| 请求路径 | 候选标签 |
| --- | --- |
| `/boot/modem_fs1` | `modemst1` |
| `/boot/modem_fs2` | `modemst2` |
| `/boot/modem_fsc` | `fsc` |
| `/boot/modem_fsg` | `fsg` |
| `/oem/nvbk/static`、`/oppo/oem_partion` | `oem_stanvbk` |
| `/oem/nvbk/dynamic` | `oem_dycnvbk` |

本机 `reports/plr110-slots/audit.json` 的 physical 表只列出 9 个启动和 super 相关分区，缺少上表六项的 PLR110 实际标签与尺寸。以上均为协议候选。默认没有任何绑定，不能把模型内的虚构尺寸当作本机布局。未访问备份或实际 NV。

## 调用契约

- 在栈外零初始化 `plrrmtfs::Store s{}`，由单线程独占。用 `start` 指定远端节点、活动槽、独占 RAM 池和句柄上限。每份基线通过 `provide` 显式绑定。调用方负责独立核验来源、标签、槽位和长度，模块仅检查一致性。只接受非空整扇区且不超过 64 MiB 的来源。基线在会话中须保持只读有效，并与 RAM 池、其他来源完全分离。
- `Slot::A`、`Slot::B` 只接受与当前活动槽一致的 `_a` 或 `_b` 标签。无后缀只有显式指定 `Slot::Shared` 才可绑定。没有自动补后缀、跨槽回退或空白卷。路径精确按长度比较，拒绝结尾 NUL、目录跳转、大小写变化和推测拼写。
- 同一节点重复 `open` 幂等。两个静态别名共用同一句柄和覆盖数据。一次 `close` 使该句柄所有副本失效。本代重开取得新 caller，仍能读到之前的 RAM 写入。不同节点不能借用。上层须保留完整代次和 caller，错误返回时不得使用输出。
- `read`、`write` 只接受本地缓冲区和经过解码的 `Vector{sector,count,bufferOffset}`。每批最多 32 个向量、128 个扇区。预检全部范围、重叠和容量后才传输。容量不足或末项非法时整批不改动目标。首次写入占用一个完整的 512 字节扇区，再次写入同扇区不追加用量。所有文件合计最多 256 个脏扇区，即 128 KiB。这是离线模型限额，与共享传输区大小无关。
- `sync` 始终报告 `VolatileOnly` 或错误，不能确认持久化。发生子系统重启或断链时先停止并清空排队请求，再调用 `shutdown` 擦除已用覆盖并撤销所有绑定。原 Store 再次启动时增加代次，caller 不复用。计数耗尽拒绝继续。

## 离线复测

在代码根目录运行 [合成回归](../tools/tests/r58/test-rmtfs.cpp)。

```sh
mkdir -p tmp
xcrun clang++ -std=c++17 -Iport-full74/device/package -Wall -Wextra -Werror \
  -O1 -fno-rtti -fno-exceptions -fsanitize=address,undefined -fno-sanitize-recover=all \
  tools/tests/r58/test-rmtfs.cpp -o tmp/test-rmtfs
tmp/test-rmtfs
```

ASan/UBSan 与独立 `-Os` 两轮均通过 320657 个断言，包含逐字节不变性和擦除检查、1024 次固定种子的读写对照、满池覆盖、限额拒绝、别名、槽位和旧代句柄。Store 占 1160 字节。用 22G100 PlrMotion.cpp 编译记录和调用全部 API 的临时包装单元独立生成 arm64e Mach-O，`-Werror -Wframe-larger-than=256` 通过，唯一未解析符号为 `_memcpy`。尚无真实基带通信或读卡证明。
