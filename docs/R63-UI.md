# R63 · R61-06 键盘与 Wi-Fi 页面卡顿，兼看 R61-01 交互

**已改待实机**。R62 的设置主线程在一次 Wi-Fi 凭据提示前等待了约 10 秒。R63 依据本机蓝牙传输能力决定是否询问可选的邻近分享服务，保留系统自己的手动输入和认证流程。另一个改动只在初始化临时中文环境时补上系统反复查不到的语言键。对该次等待的把握为中，对键盘整体和设置跟手性改善的把握为低。仍有几段长时间没有新帧，缺少足以确认同一原因的证据。

## 实机观察范围

R62 实机 `f4aff8b5186474d0` 的镜像 SHA-256 为 `412623a6f89556627c36a141e290ff3117afc5164e6d133ba6fd7cacabb4f010`。主树 README 和早期交接的轮次已落后。接手时主树 pending 与 touch-staged 均为此编号。R62 隔离树 pending 为 `9cd56ad020ba9e18`，touch-staged 为 R62。R63 隔离树起始 pending 仍为 `9cd56ad020ba9e18`，没有 touch-staged。R63 编号和实包证据见协调方独立打包记录。

本机终态快照共 23 个文件，除清单本身外的 22 项已按清单核对。xnu.log 共 963,771,060 字节，SHA-256 为 `4b62b7ca9c587a4474e63a7ba2b2a4b81267e1628e8e004f9ce382640f556ae6`。计一次终态，不相加同轮检查点或 live.log。用以下命令在 R63 隔离树复核。

```sh
source env.sh
snapshot="$HOME/Library/Application Support/Ace6T-iOS18/DeviceLogs/R62/f4aff8b5186474d0/terminal-20261220-112105-963771060"
(cd "$snapshot" && shasum -a 256 -c SHA256SUMS)
python3 -B tools/tests/r63/test-ui-r62.py
```

- 主机最后一次收到 FXUI 的时间为 2026-12-20 10:51:59.606 JST，最后一个字节在 11:20:57.009，尾段缺 FXUI 1,737.403 秒。主机按 xnu-rx 定位，本文设备事件时间用 FXUI 的 mt 和该轮 125/3 纳秒时基换算，另有 us 回调时间，三者不能直接混用。
- USB 累计丢字节 overflow 0、contention 9,675、transport 0。终态解码完整消息 3,847,599，格式异常 81，不完整 16，孤片 50。未见 type=700，OS 真实丢日志数未知。项目新增脱敏计数为 0。系统原生 `<private>` 无法恢复。
- 以 exec、uiedge 的 slot 1 和 FXUI v2 的 PID 600、TID 8301 关联设置主线程，共 1,137,854 条完整消息。只用已完整重组的诊断行计数，不输出网络名、输入内容或用户标识。

| 设备时间或事件 | 观察和限制 |
| --- | --- |
| 730.156391 至 731.656345 秒，第 4592 帧 | 同一主线程仍有 192 条完整消息，不能把整个 1.5 秒视作一次同步阻塞。 |
| 740.369403 秒起 | 正确域中 `Session Language` 缺失 51,413 次，`_languageCodeWithFallback:` 无已保存语言的完整消息 51,403 次。旧记录为小窗口统计。未证明全部高 CPU 或键盘布局重入均由缺键导致。 |
| 743.224915 秒起 | 设置报告蓝牙不可用共 5 次。744.876648 秒前后已见本版 Metal 插件的设置角色记录。xnu.log 第 255 行显示 GPU 服务发布时匹配数为 1。 |
| 876.231609 至 886.347972 秒 | Wi-Fi 进入需要用户输入的分支。第 3417978 行在 876.312953 秒发出邻近分享可用性请求，下一条同主线程完整消息在第 3427969 行报告超时，间隔 10.035019 秒。期间另有后台 XPC 活动及 slot 1 等待样本。随后本地失效错误不能证明远端服务崩溃。 |
| 1105.316781 至 1113.493660 秒，第 11774 帧 | 8.176879 秒后软件退休。另见 1113882 毫秒处 slot 1 等待年龄 9,991 毫秒。此时 FXUI 已中断，无法绑定到同一请求。软件退休也不等于面板锁存。 |

## 22G100 依据和实际改动

本机 D74AP 的 SystemOS.raw.dmg 使用 `tools/check-plr-bridge.py` 的只读 APFS 与缓存接口读取，压缩位图按块展开。主缓存 UUID `f4396c50-3779-3662-affa-0d6fa3e22fd5`，共 3,878 个镜像。下表地址仅供复核原始指令，运行时代码不用地址偏移。

| 模块及 UUID | 核对内容 |
| --- | --- |
| WiFiKitUI `f58918b2-994c-312c-9d77-7119096f0582` | `WFAirportViewController` 的实例方法 `supportsWiFiPasswordSharing` 在 0x224ffc660，类型 `B16@0:8`，原方法直接返回 YES。 |
| WiFiKit `31cf2eec-1ab2-3d48-9140-3d7da8e14dcc` | `WFNetworkListController` 的 `_promptCredentialsForNetwork:profile:` 在 0x2258a64c4。0x2258a68c8 检查 UI 能力，否时到 0x2258a6924 继续原生输入，是时在 0x2258a68d8 查询分享。 |
| Sharing `827592b3-d316-3470-b513-595a8eb31675` | `+[SFPasswordSharingService passwordSharingAvailability]` 在 0x1a5d04a2c，提交异步请求后按 10,000,000,000 纳秒建立期限，同步等信号量，失败打印相同超时。 |
| AssistantServices `f3619c19-f977-3de7-8ef3-7c46eb1363d9` | `-[AFPreferences _languageCodeWithFallback:]` 在 0x19d8766d8。先取 `com.apple.assistant.backedup` 下的 `Session Language`，非空时跳过无值语言回推。OS.raw.dmg 的 AssistantVoiceDialects.plist 支持 zh-CN。 |

### 邻近分享

[Apple 的 Wi-Fi 密码共享说明](https://support.apple.com/en-lb/guide/security/secd2015ef35/web)列出蓝牙发现要求。`device/patches/adrenometal/plr-wifi-ui.patch` 在既有 NativeAdrenoMetal 的设置进程初始化路径接入，限定 `plr-a829=1` 和 `wd=1`。传入 `plr-wifi-ui=0` 可回退。只处理该 WiFiKitUI UUID、类自身实现、匹配的类型编码和实现所属镜像。在主队列安装一次。额外保留插件的加载引用，失败则不安装。未改其他网络入口、SFClient、sharingd、认证、授权或钥匙串。未改 PlrTouchState 背光路径。

只从后台串行刷新。IOKit 查询先确认 IOAcceleratorES 可见，再查本机 bluetoothd 使用的 AppleBluetoothModule、AppleSunriseBluetooth、AppleSunriseBluetoothIPC 和通用 IOBluetoothHCIController。任一可见、错误、正对照失败、迭代器无效或状态达到 3 秒即采用原答复。连续两次完整查询均缺失时，才让原生界面走无邻近分享的输入分支。恢复在下一次有效刷新生效，通常间隔约 1 秒。主线程调用原有方法并读取原子状态，无同步 XPC 等待或凭据参数。未注册新的蓝牙客户端。

核实 IOKit UUID `04f7d956-43f8-3abe-9fe1-029087d6c97d` 的 5 个入口、系统短路径链接和 Metal 依赖。XNU 11417 的 IOService 和 IOUserClient 路径允许成功但空的端口。注册器只证明可见性。未知控制器名、沙箱隐式隐藏或驱动切换瞬间仍有误判风险。若调用先于两次有效刷新，原等待仍可能发生。核对 `PLR wifiui v1` 的 installed、transport、offered 和 sharing。transport 为 0 表示未知，1 表示这次检查缺失，2 表示有控制器。还需实际出现 offered=1 且 sharing=0 才能确认走过兼容路径。

### 临时中文环境

`device/patches/xnu/plr-session-language.patch` 在既有同版本 RAM Data 初始化和 `plr-skip-setup=1` 下运行。只有刚写入 mobile 中文模板、此前没有错误、PID 为 1、有效用户为 root 且目标设备有效才尝试。现有模板写入只允许新文件或逐字节匹配的 89 字节出厂模板。语言文件单独使用独占新建，保留已有文件，所有者 501，唯一键值为 `Session Language = zh-CN`，与该模板的 zh-Hans-CN 和 zh_CN 对应。没有写入 Siri、听写、激活、账户、键盘列表或同意状态。保留错误并记录 `PLR sessionlang v1 rc=`，rc=0 仅表示文件写成功，还要观察设置进程的实际取值和回推频率。

## 离线验证与余项

```sh
source env.sh
python3 -B tools/tests/r63/test-ui.py
```

- 两个补丁均来自独立临时源码副本的 git diff，GPU addon 仍为内核清单最后一项。以 R62 编译配方在临时副本产出 arm64e 的 kern_exec.o 和 NativeAdrenoMetalPlugin.mm 对象。前者保留旧配方警告，后者按 -Werror 编译。用零模糊补丁重新生成插件源和头，内容逐字节一致。整包验证由协调方记录。
- ASan 和 UBSan 下，同一模板初始化代码在内存写入端上对照 R62 和 R63，新环境写入语言次数由 0 到 1。既有域和模板不匹配均保留。检查无权限、前置失败、EIO、ENOSPC。错误由写入夹具返回，未实测 APFS 短写。
- 同一正向委托在确认无 BLE 传输的夹具中，是否走可用性检查从 1 到 0，恢复后回到 1。覆盖原生否决、未知、过期、错误、迭代器失效、资源释放及错误镜像。另在临时 macOS 动态库执行真实 ObjC 方法替换，按夹具 UUID 与 x86_64 的 BOOL 编码 c 测到旧值、无观测、缺失、恢复依次 1、1、0、1。初次混用 bool 与本机 BOOL 被 UBSan 拒绝，修正测试 ABI 后复测通过。arm64e iOS 的 BOOL 已静态确认是 bool，保留目标编码 B。没有伪造 22G100 运行成功或主机耗时收益。
- **未验证**。后续匹配镜像需要关联同代设置主线程、手动输入提示、触摸、首次有效帧和等待栈。仅在完整用户态流内比较分享请求、缺键频率和输入延迟。不能用没有记录推断成功。仍需区分剩余的编译锁、触摸到应用消费过程及成帧停顿，Wi-Fi 网络连通性见 [R63-WIFI.md](R63-WIFI.md)。

## 公开参考

苹果公开源码仅作接口对照，遵循各文件 APSL 声明。参考 [IOKitUser 323ead8](https://github.com/apple-oss-distributions/IOKitUser/blob/323ead896d04424f87184d8f6ff0cce811aab106/IOKitLib.c#L569-L632)、[objc4 fb26509](https://github.com/apple-oss-distributions/objc4/blob/fb265098298302243cd7eeaa1f63f0ba7786dd9a/runtime/objc-runtime-new.mm) 和 [CF dc54c6b](https://github.com/apple-oss-distributions/CF/blob/dc54c6bb1c1e5e0b9486c1d26dd5bef110b20bf3/CFPreferences.c#L252-L268)。原 Metal 插件来自 [AdrenoMetal bfb49d4](https://github.com/UniXNU/AdrenoMetal/tree/bfb49d4e7230e03898a51dea0d51c2ba79e69645)，新增独立头按 MIT。板级测试沿用 BSD-2-Clause-Patent。

K90 的 [G35 键盘记录](https://github.com/iola1999/hackios-redmi-k90-annibale/blob/16d6cf8437c3a928d0ec5f1841c1b221f440e15b/docs/analysis/2026-12-01-rca-g35-keyboard-input-starvation.md)和 [G29 编译等待](https://github.com/iola1999/hackios-redmi-k90-annibale/blob/16d6cf8437c3a928d0ec5f1841c1b221f440e15b/docs/analysis/2026-12-01-rca-g29-transition-long-frames.md)用于区分事件到达、生产新帧、最终复制，仓库为 MIT。另对照[同机 Ace6tTouchState f40f949](https://github.com/zhangxucheng018/UniXNU-ace6t/blob/f40f949963b5e7e9f4622ce301a36cda573add6f/package/Ace6tTouchState.c)的生命周期，未确认该仓总许可。以上参考没有移入其他系统版本的实现、地址或参数。
