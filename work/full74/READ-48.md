# 第 48 轮多核与显示

当前暂存[临时引导镜像 e51b760fd43c93ab](out/e51b760fd43c93ab/boot.img)，保留上一候选和单核版。本次只在 Mac 运行。[成品回读](evidence/display-48/build.json)核对了镜像内核和驱动源码，启动参数、信任缓存、卷内容配置继承原第 48 版，设备树只有每次生成的种子和芯片标识变化。第 46 轮仍为最近实发版本。

[A829 输入](../../port-full74/device/package/PlrA829.cpp)借用 [Turnip 的 IMG_BUFFER 读取](evidence/merge-48/mesa/tu_clear_blit.cc#L594)。当输入行距为 5184 字节且描述符覆盖末页时，GPU 尝试直接读取，每帧可省去 14,427,360 字节有效像素的 CPU 中转。该模式用于缩放还需实机验证。每帧检查 81 个采样点，发现不符时当前帧由 CPU 重画，后续同类输入使用原中转。采样不能发现所有局部错误。行距 5248 仍用原对齐纹理，缺尾页或其他不对齐输入复用一个私有中转区。PLR A829 的 input=0、1、2 依次代表中转、对齐直读和 IMG_BUFFER 直读，store_us 记录最终 CPU 写屏耗时。

[本机固件帧缓冲](../../port-full74/device/package/PlrDisplayOwner.cpp)行距 5088 字节，[目标行距寄存器](evidence/merge-48/mesa/a6xx.xml#L2829)以 64 字节为单位。GPU 仍写入 5120 字节行距的私有结果，CPU 每行只转出有效像素。沿用 [OPPO 同代显示控制器](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/blob/342eadca9f4e7a4443bbcfe2e5f2e09cba2a8fa2/board/opd2515/package/Opd2515DpuProbe.cpp#L238)的只读思路，在成功写屏时读取活动接口与帧计数。未操作显示路由、SMMU、面板命令或刷新配置。此处首次读取硬件寄存器尚待实机确认。

Mac 摘要按设备时钟计算每秒写屏次数，并将两个 INTF 计数分别列出。重复写入同一画面也算一次，不能当作不同画面数。硬件计数缺失时留空。[六组像素模型](evidence/display-48/scale.log)覆盖两种目标尺寸、三种行距和坏点检测。[模拟计数](evidence/display-48/rates-simulated.json)覆盖回绕、停止、重置和断行。模拟值不代表手机速度。

借用 [Pong 的 ObjC 元数据解析](https://github.com/Chengdong-Yu-Bot/UniXNU-pong/blob/3b0cf3ee4764cda6d01e69f30d1b78344b0994c5/scripts/describe-pong-metal-abi.py)，从本机使用的 [D74AP 原版缓存](evidence/display-48/metal.json)定位 _MTLDevice，大小为 600 字节。[两端接口对照](evidence/display-48/abi-check.json)确认同机两版与 [NativeMetal](https://github.com/UniXNU/NativeMetal/blob/91d38c1edbcd3bb5493a34fad80163f6ed2f1b9b/rust/backend-xnu-adreno/src/abi.rs#L47)在 v2、0x4147、标志 8 下对方法 19 的请求分别为 BoCpuMapInTask 24 字节和 SubmitManifest 4080 字节。当前为内核固定命令，应用 Metal 尚未接通。后续采用同机用户客户端与同一版 Turnip，或同时迁移两端。

本次[模拟结果](evidence/display-48/result.json)来自两条独立路径。[早期 DXE](evidence/display-48/full/e51b760fd43c93ab/early.log)在缺失 SMEM 目标信息时停止。[DarwinBoot 模拟传卷](evidence/display-48/full/e51b760fd43c93ab/wire.log)通过 38 段、8262 块整卷校验，进入 [XNU 与 APFS 初始化](evidence/display-48/full/e51b760fd43c93ab/cpu-apfs-console.log)。主核发出首个 CPU_ON 请求后，[第二个虚拟核心](evidence/display-48/full/e51b760fd43c93ab/secondary.json)从共享内存取到预期的 start_cpu 入口 0x8c4a0700c 并在那里停止。八核并发、真实 GPU、显示计数和 Hello 交互仍待实机确认。

## 原第 48 轮基线

[临时镜像 f6bf66bcc971f181](out/f6bf66bcc971f181/boot.img) 已在 Mac 构建。[成品回读](evidence/merge-48/build.json)确认内核、设备树、启动参数和信任缓存。第 47 轮 [b00c267f6d0793b2](out/b00c267f6d0793b2/boot.img)保留单核 CPU 路径。第 46 轮仍为最近实发。

## 同平台依据与实现

- [一加 Ace 6T 八核和 GPU 实测记录](https://github.com/zhangxucheng018/UniXNU-ace6t/blob/f40f949963b5e7e9f4622ce301a36cda573add6f/porting.toml) 来自 iPadOS 17。沿用该版软件 IPI 的主核初始化顺序和 A829 GMU、HFI、SMMU、命令队列。[一加 13T 的多核记录](https://github.com/UniXNU/UniXNU/blob/46e733132a52b16fb92f12802cfbe244814e6f2b/docs/devices/oneplus13t.md#L417)支持保留自 IPI。GIC 地址和两簇物理编号取本机。启用 Edge，保留系统睡眠限制、温控和原用户空间看门狗策略。
- [Mesa 设备表](evidence/merge-48/mesa/freedreno_devices.py#L1609)把 A829 归在 A8XX，参考 [Turnip 二维缩放](evidence/merge-48/mesa/tu_clear_blit.cc#L539)与[寄存器定义](evidence/merge-48/mesa/a6xx.xml#L4560)。[显示端](../../port-full74/device/package/PlrA829.cpp)只发出固定命令，按实际行距选只读导入或按 128 字节对齐的中转缓冲。GPU 只写私有结果，提交完成后 CPU 写面板。初始化或提交失败改用 CPU，丢失上下文时保留相关缓冲直到复位。
- [驱动装配过程](../../port-full74/device/scripts/plr_a829.py)使用本机提取的四份固件。诊断改用自有内存，选择本机 500 MHz 档。只读区余量不足，固件原始字节改放内核不可执行数据段。预链接后逐一核对，保留原厂签名验证。内核映射上界按 XNU 的代码段、数据段、链接信息基址三者最大值核查。[布局记录](../../port-full74/layout.json)包含十种错误布局的拒绝结果。
- [Wuji A840 的显示同步](https://github.com/K1ym/UniXNU-wuji/commit/f5acdf302cbbdacbac8ca43b19bb7710b2cce809)适合以后接入异步渲染。现阶段保留单个离线 IOAcceleratorES，应用层 Metal、Turnip 和硬件垂直同步未接通。尚无本机刷新率或提速结论。

## 电脑端证据

[整卷回执](evidence/rehearsal-48/full/f6bf66bcc971f181/wire.log)显示 38 段共 8,659,980,407 字节，固件端完成校验并[进入 XNU](evidence/rehearsal-48/full/f6bf66bcc971f181/arm64.json)。[独立 DXE 回放](evidence/rehearsal-48/full/f6bf66bcc971f181/early.log)仍在空的 SMEM 模型停止。三卷与内核执行从独立的 DarwinBoot 环境开始，不能视为完整连续开机。

[八路 GIC 寄存器写入](evidence/rehearsal-48/routes.json)用 Unicorn 执行从本轮 ArmCpu 提取的代码。[画面比对](evidence/rehearsal-48/scale.log)覆盖 1272×2800 和 1080×2378，输入行距 5184 和 5248，还检查了 CPU 回退和边界。二维命令由软件读取后模拟采样，不涉及真实 GPU。未验证八核并发、实际中断送达、GPU 上电或 Hello 交互。

[本轮内核日志](evidence/rehearsal-48/full/f6bf66bcc971f181/cpu-apfs-console.log)与[停止记录](evidence/rehearsal-48/full/f6bf66bcc971f181/cpu-apfs.json)由本轮内核执行得到。首个 CPU_ON 指向 CPU1，目标 0x100，复位向量 0x8c4a05000。

[CPU1 复位记录](evidence/rehearsal-48/full/f6bf66bcc971f181/secondary.json)使用第二个 ARM64 虚拟 CPU 读取主核调用 CPU_ON 时的内存。它通过 MPIDR 找到 0x8c5f1af40 的 CPU 数据，进入预期的 start_cpu 地址 0x8c4a0700c。测试在入口停止，尚未进入八核并发调度。早期 DXE 回放、DarwinBoot 传输和内核执行分别记录，方便辨别模拟边界。

## 实机判读

先看 PLR SMP all-ready 和两次各核 timer、ipi 的变化。PLR A829 init draw 表明同机驱动的两次绘制回读是否完成。PLR A829 frame 和 PLR copy 中的 a829=1 才计为使用了 GPU 缩放的画面。若进入回退，优先看 rc、lost、像素不符和最后一条 ACE6T_GPU。保留首帧退队、首次触点和手势松开记录。以 Hello 上滑到语言选择和持续响应为交互标准。
