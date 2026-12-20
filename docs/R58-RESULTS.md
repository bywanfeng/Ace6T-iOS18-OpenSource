# R58 设备问题离线交付

当前候选编号为 **`da5205508c18e746`**，184,717,312 字节，SHA-256 为 `bf59ead2f0e6e286feec50cdda12f9ac60d7aa2b3028a5d6505e2474460af312`。仅在原工作区的 `work/full74/out/da5205508c18e746/boot.img`。**没有提交回执或实机日志，用户报告的问题本轮实机通过数为 0。** [检查快照](R58-checks.json)中只有 R56+ 的运行数据来自历史真机。

| 归档 | 身份与用途 |
| --- | --- |
| R56+ `f32ca18d2e079845` | 上次实机，pending 保持不变 |
| R57 `6e1ef5e93d214c36` | 只读对照，复核 SHA-256 仍为 `76f2781d11900f717b15760a54ca40f824cf91cec6ac16158d3c2895c325c49e` |
| R58 首包 `b4a26500e84d7ca8` | 已过反提验证，供对照。未做最后的 Wi-Fi 日志修正 |
| R58 最终候选 `da5205508c18e746` | touch-staged 指向此包。重新编译内核、检查布局、重建内存启动镜像并反提验证 |

## 哪些代码真正进入了镜像

- **基带**。从原有映射读取 SMP2P 状态及 GLINK 条目头，最多十次，只输出有限的状态字段。[状态表和链路说明](R58-LINK.md)列出判读方法。没有初始化 MPSS、认证、主动 QMI、射频操作和实体分区访问。内核仍无已发布的基带桥，ADT 无 baseband，CommCenter 仍静态预测为 noncellular。
- **显示与界面重启**。[异常现场与扫描输出](R58-GPU.md)增加 EL0 数据中止、映射属性、边界和尺寸记录，按 PID 对照退出。R56+ 的 12 次 SIGBUS 间隔中位数为 53.807 秒，只有第一次有可定位 PC。还不能归因为单一故障。R58 没有新的 FPS 或无重启时长数据。
- **Wi-Fi**。[启动时间线](R58-WLAN.md)显示旧版首帧晚于同板的 90 秒等待上限。R57 已去除此依赖。最终候选限制首扫汇总日志，主机新增失败阶段和 DHCP 记录。看见站点不等于获得地址或可以上网。
- **日志**。[采集源与主机](R58-PRIVACY.md)抑制蜂窝进程自由文本，保留固定的状态与错误类型。反提验证了采集程序中的过滤标记，主机脚本与该编号的归档逐字节匹配。原有 watchdog 保持启用，手电筒硬件写入未启用。

实包包含 5 个 FAT 启动文件和 115 个附加文件。附加包 40,089,752 字节，剩余 2,917,368 字节。场景检查包含 7 个程序、launchd 分离签名和 8 个 CDHash、41 个进程配置、632 个启动项、错误压缩流拒绝。签名和标记检查没有运行 iOS 应用。

## 基带离线实现与缺口

[板级检查](R58-BOARD.md)从 C11 模块定位到 PLR110 使用的描述符，DSM 分配索引和数量为 3、1。公开源码中的第二段在本机已禁用，不能照搬。独立 66,043,904 字节固件包完成 63 块接收与回读，未放入启动镜像。内存池模型余量 127,860,736 字节，尚未证明运行时实际可分配、低地址 DMA 或安全世界归属。

独立 GLINK、[UIM](R58-MPSS-PROTOCOL.md)、DMS、NAS、[QMUX](R58-QMUX.md)、[RMTFS 内存覆盖层](R58-RMTFS-RAM.md)和 [MCFG 请求解析](R58-MCFG.md)完成内存测试，核心接口额外在同一套 XNU 链接参数下做隔离链接。只在内存模型内提供 CTL 分配与释放。使用合成测试，不包含可供 Apple 直接使用的业务响应，未注册真实服务。

[Apple 蜂窝桥审查](R58-BRIDGE.md)确认 22G100 上的 17 个方法选择器与两套声明一致。Qcom、Fuxi、Pong 对照仍分别缺 3、2、6 个链接符号，SDX70 和 Xigua 缺上游头文件或片段。完整桥通过数为零。单独添加 ADT 节点会改变启动选择，无法提供这些接口。

[语音插件筛选](../port-full74/device/scripts/plr_voice_hal.py)只接受固定 22G100 的 BasebandVoice 三个原文件，禁止混入 AppleAOP 和任意其他插件。原厂 CDHash 在系统信任缓存中，但本机 codesign 严格核验报告旧资源规则，故可选插件未进入镜像。音频 HAL 仍只有 Ace6tAudio。没有重签、增补原厂信任或假输入。需要单独解决输入 DMA、ReadInput、音频路由、IMS 及听筒、扬声器和麦克风。

## 其余故障与验收

| 故障 | 仍需的证据 |
| --- | --- |
| 无卡、双卡、短码、通话 | 同编号下先核对 MPSS 状态与真实控制应答，再比较物理卡槽、USIM 应用和设置。单独验收注册、系统原生 `*#06#`、数据收发和 IMS。实际拨号须另行授权 |
| 花屏、卡顿、界面重启 | 同镜像连续交互 30 分钟，核对退出 PID、故障 PC、边界、提交、围栏与实际画面。4 次历史拷贝采样无法推算帧率 |
| Wi-Fi | WPSS、命名、真实非空扫描、关联、DHCP 四步、租约、DNS 与数据收发 |
| 设置图标、电池曲线 | 验收资源读取、IconServices 缓存及实际图标，核对时间、PowerLog 历史分桶与 CPU。RAM Data 无跨启动持久性保证 |
| 扬声器、录音机 | 低音量真实听音，麦克风输入授权、硬件采集和录制回放。详见[输入链路](R57-MIC.md) |
| 相机、手电筒、测距仪 | [入口与服务](R57-CAMERA.md)分开验收。仍缺真流、标定、异常栈与 ARKit 依赖。灯光需 APID、热保护及关断证据 |
| 指南针 | [传感器](R57-MOTION.md)回归通过模拟数据，待真实三轴、磁力计校准与方向验证 |

## 离线复核

在仓库根运行，使用本机已准备的依赖和可信构建记录。新克隆不含镜像、固件、临时源码包或历史归档。以下命令不连接手机。测试中 `BLOCKED` 表示语音插件被拒绝，带 `--require-link` 的完整桥检查预期以 1 退出。

```sh
bash tools/tests/r58/run.sh
bash tools/tests/r58/run.sh --local
bash tools/tests/r57/run.sh
work/venv/bin/python -B tools/tests/r58/test_plr_mpss_memory.py --ota
work/venv/bin/python -B tools/check-plr-mcfg.py --ota
python3 -B tools/check-plr-mpss-link.py
python3 -B tools/check-plr-bridge.py
python3 -B tools/check-plr-bridge.py --require-link
```

仅在当前 touch-staged 仍对应目标且完整构建目录尚在时执行实包检查。它沿用 [R57 反提](../tools/tests/r57/test-image.py)，还会比对主机脚本、被动观测标记、界面异常与扫描汇总条件。历史对照可独立按编号运行归档检查。

```sh
python3 -B tools/tests/r58/test-image.py
python3 -B tools/check-plr-run.py f32ca18d2e079845 6e1ef5e93d214c36 b4a26500e84d7ca8 da5205508c18e746
python3 -B tools/check-plr-bus.py da5205508c18e746
```
