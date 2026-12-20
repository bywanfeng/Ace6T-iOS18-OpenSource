# R59 基带接线、构建和验收边界

**R59 候选为 `9cd56ad020ba9e18`，实机验收 0 项。** [检查结果和指纹](R59-checks.json) 记录了两次 R59 离线构建、原始 R58 链接对照、主机回归和真实包内的对象。候选仅在本机 `work/full74/out/9cd56ad020ba9e18/boot.img`，共 184,717,312 字节，SHA-256 为 `b50970f7bc14c9c42a2fb094fe6e79ce3a86a12d238b05c6acea36417a7e7cfa`。原有指针 pending 仍为 R56+ `f32ca18d2e079845`。未连接设备、操作分区、提取 NV、开机或拨号。

| 归档 | 可复核事实 |
| --- | --- |
| R56+ `f32ca18d2e079845` | 唯一有设备日志的对照，12 次 backboardd SIGBUS，间隔中位数 53.807 秒。沿用 [R58 统计](R58-RESULTS.md) |
| R57 `6e1ef5e93d214c36` | 保留历史包，无回执或设备日志 |
| R58 `da5205508c18e746` | 保留历史包，SMP2P 项方向有误，历史样本不可据此判断就绪 |
| R59 `a05710eb8a8e075d` | 首包修正 SMP2P，加入状态接口和观测，未包含完整通道 |
| R59 `9cd56ad020ba9e18` | 最终包增加独立 MPSS GLINK、Pong QRTR、只读查询、RMTFS 与只读文件服务。未注册自动启动、未装原版 ABM、未传固件 |

## 先纠正观察方向

本机 C11 的 `device/live.dts` 第 7749 行起，modem 有 `qcom,smem = <0x1b3 0x1ac>`。[一加原厂 SMP2P 索引](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8845/blob/oneplus/sm8845_b_16.0.0_ace_6t/drivers/soc/qcom/smp2p.c#L116-L117) 与[读取设备树的位置](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8845/blob/oneplus/sm8845_b_16.0.0_ace_6t/drivers/soc/qcom/smp2p.c#L722-L724) 确定 **AP 读入 435，发出 428**。与 [Pong 源码](https://github.com/Chengdong-Yu/pong-baseband/blob/817a2854bec6dad7a70ad6456dac1ad3274ca345/PongModemRuntime.cpp) 的方向一致。设备树的条目顺序不能用来猜 QRTR 节点号。

[修正的观察器](../port-full74/device/package/PlrMpssSnapshot.hpp) 只读取未缓存区域的条目头和入站 slave-kernel。两个方向都放入合法结构且互相矛盾的状态，遍历 256 种标志，确认不会以 AP 写出的 master-kernel 代替基带响应。RESTART_DONE 为握手位。[归档工具](../tools/check-plr-run.py) 隔离两个 R58 构建的错误方向观测，不将日志缺失解释为关机或无卡。

## 实际链接和实际装包

1. 在 R58 的真实 arm64e iOS 18.6 链接清单上，单独加入 [Pong 22G100 服务](https://github.com/Chengdong-Yu/pong-baseband/blob/817a2854bec6dad7a70ad6456dac1ad3274ca345/PongBasebandService.cpp) 缺 6 个符号。加入同提交的 [QRTR 实现](https://github.com/Chengdong-Yu/pong-baseband/blob/817a2854bec6dad7a70ad6456dac1ad3274ca345/PongModemQrtr.cpp#L245-L286) 后剩 4 个。再加入 [PLR110 状态接口](../port-full74/device/package/PlrModemRuntime.cpp) 后未解析符号为 0。此时为首版逻辑，记录在 before_install。没有给上游缺失的符号补空实现。
2. 第二次构建将[修订的状态机](../port-full74/device/package/PlrModemRuntime.hpp)、[真实传输入口](../port-full74/device/package/PlrMpssClient.cpp)、[单一轮询处理](../port-full74/device/package/PlrMpssOwner.hpp) 和 [QRTR 适配](R59-QRTR.md) 加入本板归档。使用本次真实归档时六项已定义，故离线加入 ABM 本身即可链接，不再重复插入这些对象。最终隔离链接有 27,203,024 字节，未解析符号为 0。独立编译中原始 ABM、原始 QRTR、适配 QRTR 分别有 8、9、5 条警告，PLR110 的两个新增对象没有警告。原始服务仅用于兼容性复核。
3. [反提检查](../tools/tests/r59/test-image.py) 实读 FAT 五项、115 个附加文件、8 个签名摘要、归档内四个对象和实际 kernel collection，逐项核对 22 个符号。主机采集器和候选包存档的副本一致。原版 GLINK 与独立 MPSS 符号并存。未更换 Wi-Fi、ADSP 和 SOCCP 共享布局。未编入上游通话追踪或身份发布路径，专用对象没有 UFS、vnode、PAS 调用、硬件映射、IPCC、线程启动和自由格式日志导入。
4. 生产路径只从现有 PMIC 线程采集有限次元数据。它读取状态、记录工作区大小和 `auto_start=0`，不创建工作线程或打开 MPSS FIFO。构建开关不提供运行时开关。当前没有安全交接的 PAS 回执来源，没有给 Apple 启动服务。ADT 无 baseband 节点，CommCenter 静态预测仍为 noncellular。[上游状态路径](https://github.com/Chengdong-Yu/pong-baseband/blob/817a2854bec6dad7a70ad6456dac1ad3274ca345/PongBasebandService.cpp#L130-L143) 会把 ready 映射到 provisioned，并预设接受值，因此整套服务不进入真机候选。

## 证据有效期和测试

- 单一所有者在同一启动代次依序接收 DTB 0x26 与主镜像 4 的真实 SCM 返回结构。运行时代码不调用认证、关机、重新分配或冷启动。无凭据时 auth 和 ready 都为 0，只表示缺少证据。有效入站位还必须没有 fatal、stop-ack 或 shutdown-ack。稳定观测也不会让既有的端口结果永久有效。
- 数据请求只进入串行队列。已有 IPA 所有者必须提供匹配的 DPM OPEN 请求与应答和端点配置，才允许 WDA GET 0x21。要求成功结果、RAW IP、上下行格式回读一致。超时 5 秒，认证观察和端口证据分别限制为 12 秒。旧代次回调、重复配对、错误端点与撤销中的请求不能把状态置为成功。没有发 DPM OPEN、WDA SET、DMS online、WDS、IMS 或拨号。静态 [IPA 管道和 GSI](R59-IPA.md) 与 Pong 5.1 布局不同，公开普通接口 (4,1) 仅为候选。
- 真实 C11 GLINK 实现与固定 Pong QRTR 在两条内存 FIFO 上运行。QMUX 的 CTL、CID 与查询分离，检查第二槽、乱序、拒绝写请求、截断、重投、通知、超时、删除、重连和失活。在同一处理循环挂载只读文件和合成 RMTFS 扇区，在 OEM 文件读取未完成时交错发送控制查询，302 项检查通过。仅返回结构化内部结果。没有向 CommCenter 交付设备码、物理卡状态或注册结果。
- [RMTFS 限额和回收](R59-RMTFS.md) 使用动态 4 MiB 低地址窗口契约，测试仅有合成扇区。内存写后读通过，强制同步失败。未取用异机校准、借用 CDSP 或写入真实文件系统。真实本机来源、分区命名和共享授权仍待确认。
- [C11 文件服务](R59-TFTP.md) 确认原厂 modem DTB 指向 `qdsp6_oemsw.mbn`。六项真实文件经双向内存链路逐字节核对 22,362,239 字节，触发 8 次 QRTR 反压，收到 1,119 次恢复通知。OEM 文件须单独绑定。尚未观察手机请求。
- [本地独立交付](../tools/stage-plr-radio.py) 保持原 38 段系统传输和启动包不变。R58 主固件容器 66,043,904 字节，R59 五项配置 309,991 字节和 OEM 文件 22,052,248 字节，共 88,406,143 字节。新增文件按 1 MiB 分 22 块验收，7 个失败场景均拒绝发布，重组后送入同一内存回归。存放在 `work/r59-scratch/firmware/c5636725110081f3/`，无 NV。文件大小不代表物理保留范围或运行跨度。

## 复测

源文件和脱敏记录可在仓库直接复核。完整实包复测还需已有的同板编译环境、固定的 [Pong 与 Qcom 归档](R58-BRIDGE.md)、原版 PongModemQrtr.cpp 和 .h、本地 C11 OTA 及板级依赖。Pong 协议引擎采用 [BSD-2-Clause-Patent](R59-Pong-LICENSE.txt)。完整构建沿用 R58 离线打包流程，在 kernel 阶段额外设置 `PLR_MPSS_CLIENT=1`。只在本机生成 touch-staged，保留 pending。缺少该构建变量只会包含采样和状态接口。

```sh
bash tools/tests/r59/run.sh
# 下面需要本机私有材料，均为离线命令。
work/venv/bin/python -B tools/tests/r58/test_plr_mpss_memory.py --ota
work/venv/bin/python -B tools/stage-plr-radio.py --prepare --owner
bash tools/tests/r57/run.sh
bash tools/tests/r58/run.sh --local
bash tools/tests/r59/run.sh --local
python3 -B tools/check-plr-run.py pending 6e1ef5e93d214c36 da5205508c18e746 a05710eb8a8e075d touch-staged
```

## 后续验收

当前包可观察元数据，无法单凭启动本包恢复蜂窝。先证明交接时 MPSS 是否已运行、认证和所有权，核实 [C11 的 DSM1 单区配置](R58-BOARD.md)、低地址租约、RAM 交付、缓存同步和故障回收。接管已运行的队列与初始化全新队列须分开。接入真实中断与串行线程后，观察 IPCRTR HELLO、服务增删和同代次的只读应答。分别核对物理槽、应用、CommCenter 角色、运营商注册、原生短码、数据、IMS 和双方音频。实机启动与实际电话均需独立授权。

R57 的 GPU、扫描、DHCP、亮度与灯光测试，R58 的采集隐私、协议、归档和 C11 12 项检查已重跑。主机仍拒绝原厂 BasebandVoice.driver 的旧式资源封装，未启用。渲染异常、软重启、Wi-Fi、图标、电池图、扬声器和录音、相机及手电筒、指南针、测距仪均没有本版实机通过证据。保留 [R58 问题清单](R58-RESULTS.md) 与旧日志作为对照。
