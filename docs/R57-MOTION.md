# R57 指南针与惯性传感器

截至本次离线检查，传感器请求、数据解析和 HID 发布路径已经写入工程。**尚无同一版本 PLR110 的真实 SNS 样本、IOHIDEventDriver 匹配、CoreMotion 消费或指南针转向证据。** 本项没有访问手机，未做实机验收。

## 本地证据与实现

- 设备固件缓存 `work/plr110-fw-cache/adsp/{adspr,adsps,adspua}.jsn` 分别给出 `root_pd`、`sensor_pd`、`audio_pd` 和实例 74。按这三份文件提供 SERVLOC 服务，音频域还提供 `avs/audio`。ODM 解包目录的 `etc/sensor/config/molokai_mtp_{lsm6dsv,mxg4300}_0.json` 支持 LSM6DSV 与 MXG4300 作为候选硬件。配置存在无法证明 ADSP 已加载配置。
- [plr_motion.py](../port-full74/device/scripts/plr_motion.py) 只改暂存副本。复用 Nuwa `3a90d559` 的 QRTR 以及已有的 ADSP GLINK，在 `queryApm` 第一次轮询前登记 `IPCRTR`。开关为 `ace6t-adsp-probe=1 plr-motion=1`。去掉后者即可关闭传感器客户端。
- [PlrMotion.cpp](../port-full74/device/package/PlrMotion.cpp) 在 ADSP 线程中处理握手和服务发现。释放待启动的 WPSS 后才订阅数据。音频常驻时借用现有轮询，其他路径在原线程每 5 ms 轮询。首次等样本最多 10 秒，所有流停止更新 5 秒后退出传感器轮询。已有音频工作可以继续。没有直接碰传感器总线、电源或复位。
- QRTR 的 8 个 4096 字节接收缓冲区和 16 个 256 字节发送槽用静态空间。单次发送只需容纳三个域的 SERVLOC 响应或 SNS 请求，因此暂存的 QRTR 限制发送为 256 字节，避免在内核栈放 4 KiB 数组。每次只排出至多 4 个待发包。
- [PlrMotionProtocol.hpp](../port-full74/device/package/PlrMotionProtocol.hpp) 实现 QRTR 服务 400 上的 QMI `0x20` 请求及 `0x21/0x22` 通知。三个独立端口查询 `accel`、`gyro`、`mag` 的 SUID，目标采样率 50、50、25 Hz。按 [libssc 消息常量](https://codeberg.org/DylanVanAssche/libssc/src/branch/main/src/libssc-common-private.h)、[消息结构](https://codeberg.org/DylanVanAssche/libssc/src/branch/main/data/ssc-common.proto) 及 [sensorbox-ssc 的 QMI 资料](https://docs.rs/sensorbox-ssc/0.1.1/sensorbox_ssc/qmi/) 校对。只接受匹配端点和 SUID、递增时间戳、有效精度、有限数值的三轴测量事件 1025。批量通知取最新值。
- [PlrMotionHid.cpp](../port-full74/device/package/PlrMotionHid.cpp) 在独立线程处理首个有效样本后发布对应的内置 IOHIDDevice。按 `PlrMotionHid` 父类限制驱动匹配，避免影响触摸屏。三个设备的应用集合为 `0xFF00` 下的 3、9、10，物理集合为 `0x20` 下的 `0x73`、`0x7A`、`0x8B`。单位依次为 0.001 g、0.1 度/秒、0.1 µT。使用整数解析 IEEE 754，未注入静态姿态或方向。

## 可复核的离线结果

在仓库根目录运行以下命令。临时文件写在 `work/r57-scratch/motion`。

```sh
work/venv/bin/python -B port-full74/device/scripts/plr_motion.py --self-test
```

- [主机测试](../port-full74/device/package/PlrMotionHostTest.cpp) 在 ASan 和 UBSan 下让实际的 GLINK、QRTR 与内存模拟对端交换数据。通过 303 个模拟三轴报告、50000 轮单位换算和报文变异。覆盖无服务超时、停止更新超时、端口与 SUID 错配、精度为零、重放、截断、错误长度、非有限值、合并采样及循环 FIFO。测试中的 `malformed=1` 是刻意损坏的报文。测试文件不参与内核编译。
- 本机 `work/xnu-build/source/IOHIDFamily` 下的 Apple IOHIDDescriptorParser 已按严格模式解析三个实际描述符，校验每个 6 字节报告的主集合、物理集合、三轴用途、位偏移、范围和单位指数。缺少这份源码时命令会明确输出 `SKIP`。
- 使用 22G100 的 XNU 编译记录在独立目录生成 `QcomQrtr.o`、`PlrMotion.o`、`PlrMotionHid.late.o` 和适配后的 `Ace6tAdsp.o`。前 3 个目标以 `-mgeneral-regs-only` 编译，反汇编里单次栈分配的最大值分别为 304、352、224 字节。这些数字不代表整条调用链峰值。HID 的 207 个虚表槽通过校验，依赖的 51 个 IOHIDDevice 符号均由既有触摸绑定覆盖。此检查仅覆盖独立对象。

## 真机日志和验收条件

只使用匹配构建的启动日志。主机测试也会打印相同前缀，需隔离。

| 观察到的日志 | 可作出的判断 |
| --- | --- |
| 缺少 `PLR motion IPCRTR registered=1` | 先定位 `ACE6T_ADSP`，检查放大器探测、固件启动、GLINK 初始化以及启动参数。 |
| `up=0` 或 `hello=0` | 分别检查 DSP 是否发起通道打开、QRTR 握手和远端缓冲。 |
| `hello=1` 且 `sns=0:0` | 远端尚未公告服务 400。检查传感器保护域、SERVLOC 请求与固件所需的额外服务。 |
| `request=lookup` 之后 `empty` 增长 | 查看 SEE registry 及 ODM 配置是否需要 Android 用户态提供。当前没有实现完整的 Android registry。 |
| `config_queued=1` | 请求已排队。必须分别看到三路 `samples` 递增和真实 `accuracy/xyz`。 |
| `HID published=1` 且 `driver=1 rc=0` | HID 创建、匹配和提交成功。仍需观察系统消费和应用行为。 |

真机应验证静置时加速度模长约 1 g、陀螺接近零，运动时三路随姿态变化，磁场不恒定。当前假定 SEE 已按 ODM 配置处理安装方向。校准、轴向和三路时间对齐仍需真机对照。最终以指南针转动、放平和倾斜时的实际响应作为应用验收，测距仪、相机与 ARKit 需单独检查。
