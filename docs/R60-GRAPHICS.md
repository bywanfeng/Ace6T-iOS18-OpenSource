# R60 设置行图形与桌面图标

## 当前结论

R59 主归档 `9cd56ad020ba9e18/xnu.log` 第 298–299 行记录了 Preferences 的 Info.plist 和 Assets.car 读取成功。第 5716–7143 行可数到 SpringBoard 的 269 次 CoreGraphics 无效上下文报错。最先 4 条是非空上下文上的 `CGBitmapContextGetColorSpace`，后来 265 条为空上下文，其中 14 条来自 `CGBitmapContextCreateImage`。一次绘图失败可以引发多条后续报错。日志没有相应调用栈，无法将报错归因到某一行图形、某个应用图标或 GPU 提交。续录与主归档分开计数。

R60 增加诊断。原卷、主机模拟、独立 arm64e 编译已核验。实机的图标请求结果、桌面显示、设置行显示和花屏均待同镜像验证。

## 22G100 原卷证据

- Preferences 的 40 个 `com.apple.graphic-icon.*` 字符串均有 MobileCoreTypes 类型声明。39 个声明含 `ISGraphicIconConfiguration`，余下的 payment-and-contactless 使用 `UTTypeIconName`。
- 设置应用的 Assets.car 只有 AppIcon 与 AskSiriHow 两种资源名。下表三种行图形分别在 CoreGlyphs 的目录中包含 5 个 Vector Glyph 和 9 个 Image 条目。目录存在只能证明输入资源存在。
- Preferences 的 `initWithType:` 与 `initWithBundleIdentifier:` 两个调用点分别在 `0x10002ed20` 与 `0x10002ee34`。两条分支共用 `kISImageDescriptorTableUIName`，设置缩放和边框后进入 SwiftUI 异步图标视图。原版命名描述符工厂每次新建 29 × 29 点对象。另一个调用点 `0x100076ca8` 使用空描述符，探针不覆盖该分支。
- `ISIcon.CGImageForImageDescriptor:` 在 `0x1aebb6c24` 有替代图路径。旧探针有非零像素时，仍可能拿到替代图。新增探针用 `imageForImageDescriptor:` 获取图像对象，读取可用的 `placeholder` 和 `CGImage`，单独报告占位状态。它没有执行实际 SwiftUI 视图。

| kind | 请求 | 类型配置或用途 |
| --- | --- | --- |
| 0 | `com.apple.Preferences` | 同尺寸的应用图标对照 |
| 1 | `com.apple.graphic-icon.wifi` | 蓝底白色 wifi |
| 2 | `com.apple.graphic-icon.battery` | 绿底白色 battery.100，原卷别名指向 battery.100percent |
| 3 | `com.apple.graphic-icon.gear` | 灰底白色 gear，用于通用图形对照 |

## 采集与判读

`org.unixnu.ui-probe` 以 mobile 独立执行 `ace6t-touch-state --ui-probe`。第 160 和 210 秒各安排一轮，在原有 `PLR icons v1` 之后分别请求上表四项的 2× 与 3× 图像。240 秒有进程退出定时器。只有该诊断进程加载图标框架。每条请求前检查 22G100 接口类型与尺寸，异常按条处理。若框架阻塞、进程崩溃或日志缺失，样本可不完整。探针没有显式清缓存、写缓存文件、修改界面或输出像素。系统的 `findOrRegisterIcon:` 会参与正常查询，可能预热缓存。

`PLR graphic v1` 各字段含义如下。

| 字段 | 记录含义 |
| --- | --- |
| sample、kind、scale | 轮次 0 或 1、表中类型、请求倍率 2 或 3 |
| placeholder | 0 为对象自报非占位，1 为占位，2 为未知 |
| w、h、alpha | 实际像素尺寸与原尺寸 alpha 非零像素数，目标尺寸通常为 58 或 87 像素 |
| opaque、span | 缩到 16 × 16 后 alpha ≥ 240 的像素数，以及这些像素去预乘后的近似亮度极差 |
| rc | 0 读到像素统计，1 类或参数缺失，2 接口不匹配，3 空对象或空图，4 尺寸异常，5 分配失败，6 取像素失败，7 Objective-C 异常 |

先比对同轮同倍率的应用对照与三种图形。只在类型图上出现占位或空图时，优先核查类型注册、符号获取和 IconServices。若四项均出错，先看返回码、缓存目录状态、图标服务及图形上下文。非零 alpha 也可能对应只有底色的图块。亮度极差会受到边框影响，不能据此认定符号正确。图形统计正常且实机仍缺图时，继续核对异步视图、图层合成与最终呈现。插件的 `PLR metal v1 role=3 event=0` 只证明该进程执行了返回空设备分支，CPU 渲染成功须另验。

## 离线复跑

```sh
bash tools/tests/r60/test-icons.sh
python3 -B tools/tests/r60/test-graphic-source.py
python3 -B tools/tests/r60/test-graphic-source.py --catalog
```

第一项使用 macOS SDK、模拟 Objective-C 对象和生成图像，运行原有 117 组及新增 120 组组合和拒绝用例，启用 ASan 与 UBSan。后两项需要本机 `packages/d74ap/ipsw/22G100/{OS,SystemOS}.raw.dmg`，只读检查原卷、Preferences 哈希、构建号、dyld 缓存、15 个方法签名和若干调用点。带 `--catalog` 时，macOS 的 assetutil 在临时目录读取两个原版目录文件副本。脚本不加载 iOS 可执行文件、不访问设备，输出固定标明 `runtime=unverified`。
