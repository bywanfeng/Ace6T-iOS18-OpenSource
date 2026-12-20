# R64 音频域授权回归

**未实现/阻塞**。真实 VMID、映射及功放保护没有提供者，本轮持续静音，出声把握 **0%**。No test needed this round。这里只验证授权判定和错误路径。R62 设备基线、日志时钟及缺口见 [R64-DSP](R64-DSP.md#基线及缺口)，播放条件见 [R64-PLAY](R64-PLAY.md)。

## 复现

在 R64 隔离根目录执行。两条命令均启用 ASan 和 UBSan，输出在临时目录。默认组只需要工程头文件和编译器。第二条还需本机 C.11 设备树和固定库。

```sh
source env.sh
python3 -B tools/tests/r64/test-domain.py
python3 -B tools/tests/r64/test-domain.py --local
```

- [主机测试](../tools/tests/r64/test-domain.cpp) 直接包含 [PlrAdspGrant.hpp](../port-full74/device/package/PlrAdspGrant.hpp)，分别以 legacy 与 EXIDS 布局调用 inspect。两种布局共 90 个寄存器在第二次读取时逐一注入变化。覆盖精确和带掩码的 SID 冲突、全局故障、故障策略、路由中的 bank、已启用的 bank、空位不足和 128 项边界。
- acquireRpc 和 authorize 使用同一套合成所有权回调。覆盖逐个拒绝 195 个 4 KiB 数据页、首尾撤销、不同代次及密钥、两份 VMID、四个 SID、IOVA 高位标签与 4 GiB 边界。失败时输出清空。所有权缺失时始终拒绝。
- [运行器](../tools/tests/r64/test-domain.py) 另外在临时副本中仅切换一次预处理守卫，使用合成窗口和记录函数运行 surveyRpc 的内核分支。分别在两个新进程测试窗口打开失败及成功。无效收据或已有所有者时不探测。首次失败读 0 次，成功读 90 次，均只输出一次，随后 100 次无授权调用未重开窗口。这是主机模拟，不能验证 arm64e 真机寄存器可访问性。

## 固定库与结果

`--local` 核对 C.11 的 `device/live.dts` 摘要、apps SMMU、VMID 22 与 37、两组带掩码的 SID，分别展开 4 个精确值。另核对 [ArmSmmu4K 固定提交](https://github.com/UniXNU/ArmSmmu4K/tree/83969cd874503e65997ff7639f7dcf3d0a92cd17) 的 12 个输入文件。该组件许可为 MIT。独立编译表生成、上下文、审核、寄存器程序、流和表内存 6 个原始 C 单元，仅调用 RAM 表生成和只读观察入口。寄存器写回调一旦触发立即中止。

上述两组均已在主机通过。FastRPC 和 PCM 各 3 个页表页，各读取 1,536 个描述符。分别将 195 和 3 个数据页逐一错映射及移除，198 次错映射、198 次缺页均被审计拒绝。FastRPC 的 195 次错映射也都经实际物理表读取接口阻止授权。额外映射、执行权限变化、跨 2 MiB 边界表不足和读预算不足均拒绝。两类流各验证两种布局，覆盖上下文故障、TTBR 偏差、读表前后 TCR 变化和错误路由。没有触发寄存器写。

物理地址、IOVA、上下文编号、虚拟所有者与故障均由测试夹具提供。未在设备分配、移交或启用任何资源。线上仍需同代所有者提供真实 VMID 归属、映射和一致性证明，保证授权期间独占、故障隔离和撤销后静止，另需两路功放的独立校准及保护。
