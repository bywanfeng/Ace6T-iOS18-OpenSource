# 第 46 轮 · 修复应用扫描漏读下层目录

[已单次临时引导](out/a6a9f60bcdbb07eb/submitted.json)，fastboot 发送及 Booting 均为 OKAY。启动结果需实机确认。

[合并触控镜像 a6a9f60bcdbb07eb](out/a6a9f60bcdbb07eb/boot.json) · [镜像回读](evidence/merge-46/build.json) · [内核补丁](../../port-full74/device/patches/xnu/plr-union-app-scan.patch) · [社区版本和原始补丁摘要](evidence/merge-46/origin.json)

[第 45 轮实机](REVIEW-45.md)首次异常为 SBApplicationController._systemAppInfo 为空。FrontBoard 用主包标识查询本地应用库。系统能直接执行 SpringBoard，不保证启动时的批量扫描也能列出它。

## 直接依据

[D74AP 22G100 原包列表](evidence/merge-46/dirs.txt)显示 /System/Library/CoreServices 在联合挂载上层 SystemOS 只有两个版本 plist。下层 OS 有 52 项，包括 21 个应用和 SpringBoard.app。两个版本文件同名。XNU 的普通路径查找本来就可以回落到下层。第 45 轮的 getattrlistbulk 在上层 EOF 后直接返回零项。getdirentries64 在交付上层最后一批时即可标记 EOF，调用方可以提前停止。

[Nuwa 的批量目录续读](https://github.com/pubglite55/UniXNU-nuwa/blob/d82fc195e22df547770e56ae16648db91c1be429/patches/xnu-11417/native-union-getattrlistbulk.patch)、[下层目录判断](https://github.com/pubglite55/UniXNU-nuwa/blob/d82fc195e22df547770e56ae16648db91c1be429/patches/xnu-11417/native-union-lower-directory.patch)和[末批 EOF 处理](https://github.com/pubglite55/UniXNU-nuwa/blob/d82fc195e22df547770e56ae16648db91c1be429/patches/xnu-11417/native-union-readdir-eof.patch)已合入。批量读取时沿用 XNU 目录偏移锁，切换前复查开放权限和目录授权，保持打开关闭配对，排除快照。保留卷的原生 FSID，不改签名策略、看门狗、三卷介质和触控。

[xsim 同类崩溃](https://github.com/StackFlip/xsim-linux/commit/f53a8842680e79661023c4919ef760a0c37b6339)与[后续挂载表修复](https://github.com/StackFlip/xsim-linux/commit/57a26b1f556468e069ff16d5eaa114b7004f714f)说明，应用已扫描仍可能因卷身份查询失败而无法注册。xsim 是另一套兼容层。本轮不改卷号，也不主动丢弃同名项。是否还有卷身份问题要看实机。

## 本轮判读

[离线验证](evidence/merge-46/scan-test.txt)直接编译本轮 XNU 两处目录切换分支，以模拟的文件系统调用和权限结果验证偏移重置、末批 EOF、拒绝和失败路径。与原包清单分别核对，尚未执行真机 LaunchServices。

- PLR LSdir bulk 记录进入下层后的首批数量。PLR LSdir readdir 记录另一条路径的目录切换尝试。两者都不等于应用注册成功。
- PLR LSapp 记录指定服务首次查询 SpringBoard.app 的目录属性结果和卷号。PLR LSvol 记录 lsd 或 SpringBoard 通过 getfsstat64 收到的根目录挂载项。只在实际调用对应接口时输出。
- [Mac 判读器](bootresult.py)按同一 PID 的异常正文和 0x1d88906e4 调用点识别原错误。若目录确实可见而原错重现，进一步查注册结果、卷标识与 FBS 的应用身份索引。若出现新异常则以新栈为准。
- 验收仍需 SpringBoard 稳定报到、主屏幕可见并响应真实手势。USB 接收成功或已有首帧不能证明进入桌面。
