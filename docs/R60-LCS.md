# R60 首次 SpringBoard 退出与扩展宿主对照

R60 增加了只读观测。没有改桌面、重建 LaunchServices 数据库、启动扩展、修改应用身份或跳过异常。**尚未证明启动异常已修复。**

## 历史证据

R46 的 xnu.log 第 1594、1603 行，R49 的 1098、1107 行，R59 的 6600、6609 行都出现 SpringBoard 退出状态 6 和可变集合插入 nil。按 22G100 的 libobjc 异常入口、相邻导出与 16 KiB 对齐还原三组四帧。第二帧均在 objc_exception_throw +0x58，第一、三帧对应 CoreFoundation 取堆栈和构造异常。第四帧均为 0x25310ba1c。

对应的 LCSCaptureApplicationMonitor._processMetadataChangeForBundleIdentifiers: 先在 0x25310b9f8 添加扩展 ID，在 0x25310ba04 取 containerBundleIdentifier，0x25310ba18 第二次调用 addObject: 后返回到 0x25310ba1c。这定位了空值传递点。R59 后段反复 SIGTRAP 需要单独调查。

LCSExtension.containerBundleIdentifier 依次取 applicationExtensionRecord、containingBundleRecord、bundleIdentifier。扩展记录优先来自身份对象，缺失时再试 UUID、bundle ID。已有非空扩展记录但缺父记录时，这个回退不会重新执行。CoreServices 的扩展记录会先检查弱父引用，如需查库则使用记录 +0xe0 的单元号。0x18296ab3c 查无单元，或 0x18296ab4c 宿主类型字段 +0xa8 不等于 2，均可能得到空父记录。0x1829600cc 另有受限可见的扩展记录分支。这些分支仍需实机区分。

R59 第 5247、5614 行，旧 FXLOG 启动后 121.753、129.607 秒，SpringBoard 报告扫码扩展无法确定容器。22G100 字符串与 LCSExtension.visibilityOverride 的 0x253112798 判空路径相符。崩溃栈缺少当时处理的目标身份，不能直接把扫码扩展认定为致命调用。

22G100 OS 有 187 个原生和 40 个 staged 应用同时具备 ID 与可执行文件，合计 227 个唯一 ID。R59 第 3219 行扫描数吻合。两个系统卷中有可执行文件的 com.apple.securecapture 扩展共三个，扫码在下层，Camera 与 Magnifier 在上层。后二者另有无可执行文件的占位目录。R59 第 266 行有 staged bind 成功标记。R46、R49 无该标记也出现同一栈。现有证据不能说明覆盖目录或删除占位应用能修复问题。

## 采样与字段

一次性 --ui-probe 使用 mobile 身份和 utility 串行队列。相对该助手启动 110、130、179 秒采样，计时起点与旧 FXLOG 不同。保留 v1 首次扩展、父记录、宿主、成员及输出顺序。v2 复用这些对象，每项额外至多三次顶层查询。三轮各三条 v2，单条正文最多 156 字节。超过预定时刻 8 秒后不再开始下一项 v2 查询，不能中断已开始的同步 LS 工作。助手原有 240 秒上限不变。

PLR LCS v2 中 sample 是采样序号，item 为 0 扫码、1 相机、2 放大器。ms 和 end 是本项起止的系统 uptime 毫秒。

| 位号 | 字段 | 来源 |
|---|---|---|
| 0 | bid | 按扩展 ID 查询，复用 v1 首次父记录 |
| 1 | url | 按已知扩展目录 URL 查询 |
| 2 | child | 按宿主 ID 取得成员集合，选唯一同 ID 子记录 |
| 3 | urlchild | 按已知宿主 URL 查询，禁止占位，选唯一同 ID 子记录 |
| 4 | uuid | 仅用未受限且 ID 匹配记录的真实 NSUUID 回查 |

src 是来源位号加一，优先 child、bid、url、urlchild，0 表示未选择。have、same、reuse、err 按表中位号分别表示取到 NSUUID、与选定 UUID 一致、复用了首次扩展对象、额外查询返回 NSError。首次查询错误仍看对应 v1。完整一致通常为五个状态均为 10 且 have=same=31。原始 UUID 不输出或持久化。

| 状态值 | 解释 |
|---|---|
| 0 | API 不可用 |
| 1 / 2 / 3 / 4 | 扩展记录不存在、ID 为空、ID 不符、记录受限 |
| 5 / 6 / 7 / 8 / 9 | 父记录不存在、ID 为空、ID 不符、记录受限、占位 |
| 10 | 目标扩展和非占位父记录的 ID 都匹配 |
| 11 / 12 | 无匹配成员，或列表不支持、超过 64、存在重复 |
| 13 / 14 / 15 / 16 | 宿主不存在、ID 不符、受限、占位 |
| 17 / 18 / 19 | 观察器本地异常、过期未查询、无可信 UUID |
| 20 / 21 | 宿主 ID 缺失、成员集合为 nil |

若 bid=5 而 child=10 且 have=same=31，先检查独立扩展反查宿主单元的路径，以及 reuse 是否提示同一对象因查询宿主而刷新弱引用。若 bid=10 而 uuid=5 或 6，关注按 UUID 返回的记录和早期身份缓存。若 URL 路径与 ID 结果冲突，结合 v1 字面路径、fsgetpath 与文件可见性再查分层挂载。

运行 bash tools/tests/r60/test-lcs.sh 可重放主机合成测试。助手处在独立进程，不能直接观察 SpringBoard 自身的缓存、权限和时序。主机测试通过和设备修复需分别验收。
