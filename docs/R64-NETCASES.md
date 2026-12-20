# R64 联网与网页故障的分层对照

**仅诊断**。公开资料未找到 PLR110 在 22G100 同一次运行中同时证明取址、DNS、外网 HTTP 和 Safari 子进程启动的记录。以下均为维护者实机报告，本文没有访问手机、发起设备网络请求或更改配置。

| 实机对照 | 可采用的判断方法 | 限制 |
| --- | --- | --- |
| [Pong · 22G100，记录 287](https://github.com/Chengdong-Yu/pong-baseband/blob/817a2854bec6dad7a70ad6456dac1ad3274ca345/README.md#L3-L7) | 排除 Wi-Fi 后，原生 HTTP 收到 200。先确定目标接口再判断业务结果。 | 该次仅验蜂窝，未给出 Safari 进程状态。 |
| [小米 Pad 6 Pro · 22H374](https://github.com/document97/UniXNU-liuqin/blob/099f2869e51b17c740c449c9432351bc7aae203a/README.md#L43) | 已出现网页内容，随后瓦片异常，浏览 10–60 秒后出现 WebKit.GPU 被系统终止、白屏。 | 这是启动后故障。启动被拒须单列，无法据此判断网卡。 |
| [同机 PLR110 · iPadOS 17.7.11（21H461）](https://github.com/zhangxucheng018/UniXNU-ace6t/blob/f40f949963b5e7e9f4622ce301a36cda573add6f/README.md#L25) | WiFiKit 有服务 ID 和地址后，连续三次分别验证 DNS、TCP、HTTP。 | 开放校园网，未证明加密 5 GHz 或 Safari。 |
| [EVB10 · iPadOS 17](https://github.com/Ken-u/UniXNU-evb10/blob/8ae5c74f52aff52adab778561c7e6dac9d31dc78/docs/network.md#L121-L124) | wifi19 记录 DHCP 后的 DNS 与 36 条出向 TCP 连接。早一轮 wifi17 记录 105 MB TCP 下行。 | 两次运行分开统计。均未观察屏幕，流量也可来自后台。 |
| [同机 PLR110 · iOS 27.0.1（24A446）](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/blob/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c/README.md#L39-L53) | 同列 DHCP、HTTP(S)、Safari 可用，另记 Wi-Fi 开关后可能停扫。 | 版本不同，未提供分阶段原始记录。 |

## 同一次关联内的四项判据

1. 取址后独立核对 en0、当前服务、可用网关和默认路径。重连或换代后重新计。
2. 核对普通系统解析器返回结果。DNS 查询发出不足以证明解析成功，缓存命中和连接复用可能没有新的查询。
3. 在另获授权的普通测试环境下，用独立原生 URLSession 对已授权的公开小资源进行一次 HTTPS GET。[禁用蜂窝回落](https://developer.apple.com/documentation/foundation/urlsessionconfiguration/allowscellularaccess)并核对实际出口。[按事务检查](https://developer.apple.com/documentation/foundation/urlsessiontasktransactionmetrics)网络加载、连接复用、代理与重定向，保留标准 TLS 校验，验证最终状态与预期内容标记。仅见 443 双向流量或任意 200 都不够。
4. [WebKit 进程分工](https://docs.webkit.org/Deep%20Dive/Architecture/WebKit2.html)要求单独核对 Safari 与对应子进程的启动、退出及可见绘制。已有合规测试应用时可用 [WKWebView 纯本地无外部资源页面](https://developer.apple.com/documentation/WebKit/WKWebView/loadHTMLString%28_%3AbaseURL%3A%29)比较[导航完成](https://developer.apple.com/documentation/webkit/wknavigationdelegate/webview%28_%3Adidfinish%3A%29)、[内容进程终止](https://developer.apple.com/documentation/webkit/wknavigationdelegate/webviewwebcontentprocessdidterminate%28_%3A%29)和实际绘制。这一对照不能替代 Safari 自身的启动记录。

原生外网请求成功且 Safari 子进程失败时，分别保留两项结果。若只有启动失败且无独立网络证据，外网状态为**未验证**。
