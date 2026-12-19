# 第 45 轮实机 · SpringBoard 加载应用时缺少自身信息

[镜像 2b3711a0a244a242](out/2b3711a0a244a242/boot.json) · [原始日志](out/2b3711a0a244a242/xnu.log) · [修正后的本地摘要](evidence/springboard-45/summary.txt) · [按进程配对的记录](evidence/springboard-45/result.json)

三卷整卷回执为 8,659,980,407 字节，8,262 块。显示共复制和退队 4 帧，S3910 已接入 IOHIDEventDriver。没有桌面或触控交互证据。第 45 轮的手机恢复状态未核实。

## 首次异常

[第 875 行](out/2b3711a0a244a242/xnu.log#L875)记录 PID 26 以 SIGABRT 退出。[第 948–958 行](out/2b3711a0a244a242/xnu.log#L948-L958)保留 32 帧，仍标记栈未到底。CoreFoundation 报 NSInvalidArgumentException，原因为 `*** -[__NSSetM removeObject:]: object cannot be nil`。第 957 行两条消息之间换行丢失，原自动摘要漏掉第一条。Mac 已按第二条消息标记拆分并单独回放，保留采集原件。第一条正文末尾的附带堆栈有截断，完整的错误原因和独立的 32 个地址均已收到。

| D74AP 22G100 去滑动调用点 | 依据 |
| --- | --- |
| 0x1d888e76c | [FrontBoard 的 FBSystemAppBundleID](evidence/springboard-45/target.txt#L2) 取 [mainBundle 的 bundleIdentifier](evidence/springboard-45/bundle.txt)。[原包 Info.plist 与 launchd](evidence/springboard-45/app.txt#L1-L4)确认预期标识 com.apple.springboard 和可执行文件路径。运行时传入值未直接记录。 |
| 0x1d888e780 与 0x1d888e78c | [按标识查询已安装应用并保存结果](evidence/springboard-45/caller.txt#L168-L179)。[类与字段](evidence/springboard-45/target.txt)是 SBApplicationController 的 _appLibrary（+0x38）和 _systemAppInfo（+0x40）。 |
| 0x1d888e898 与 0x1d88906e4 | [调用 _loadApplications:remove:](evidence/springboard-45/caller.txt#L301)后，[直接从 +0x40 载入参数](evidence/springboard-45/caller.txt#L68)交给 [removeObject:](evidence/springboard-45/caller.txt#L138)。异常在逐个枚举前发生。 |

共 15 个 SpringBoard 进程收到信号 6 的退出请求。只有首个 PID 留有异常栈，不能断定另外 14 次的抛出点。[第 1546 行](out/2b3711a0a244a242/xnu.log#L1546)记录从 backboardd 开启监控起 190 秒无成功报到，看门狗报告诱发崩溃 0 次。第 45 轮无需通过调整超时来解释这次错误。

## 当前边界

[xsim 的同类案例](https://github.com/StackFlip/xsim-linux/commit/f53a8842680e79661023c4919ef760a0c37b6339)与本机字段、调用位置吻合。后续只跟踪主包标识、LaunchServices 对该包的注册及 FrontBoard 过滤。同轮两次映射 csstore 只能证明缓存文件被映射。尚无证据区分标识读取异常、应用未注册和已注册却未被返回。没有改动三卷、看门狗或手机。
