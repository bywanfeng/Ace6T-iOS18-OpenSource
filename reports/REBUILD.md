# 在原 Mac 离线复核与重建

本文使用现有 PLR110 工作区。所有命令都从项目根目录依次执行。手机可以保持断线。已经下载的系统包、实机资料和备份均保留原件。这里只复用本地缓存，不执行上游启动菜单、刷写流程或硬件访问。

## 当前主线

[PLR110 完整构建](../port/README.md)使用 UniXNU 命令行生成独立的 arm64e 内核和 RELEASE 对照，然后执行严格的扩展预链接。旧对照保留原来的编译失败供复查。两条流程的数值请分开阅读。

```sh
cd "${PLR_PROJECT_ROOT:-$(pwd)}"
python3 port/build.py
python3 port/verify.py
python3 port/check-abi.py
```

预链接成功后用 `python3 port/verify-collection.py` 核验最终集合。如果预链接因缺少引用拒绝写出，可用 `python3 port/gaps.py` 统计这一次拒绝的唯一目标和引用位置。`python3 port/verify-collection.py --diagnose` 仅在内存复核相同输入及失败结果，结束时仍以失败退出。没有放宽缺失检查。

## 1　核验存量

```sh
cd "${PLR_PROJECT_ROOT:-$(pwd)}"
bash scripts/check-offline.sh
bash scripts/check-offline.sh --full
```

以上两条检查用 macOS sandbox-exec 禁止子进程联网和文件写入。快速检查会比对清单、核心产物和保存的测试结果。完整检查还会重新读取两份系统包、主要解压结果、两个压缩版本及分段，消耗数十 GiB 的本地读取。最后一行应包含 `OFFLINE CHECK PASSED`。详见[验收内容](../scripts/check-project.py)和[本机记录](../work/full-offline.log)。通过说明证据与约定的基线一致。现有基线包含内核链接失败。

## 2　准备重新生成派生文件

以下操作会更新构建目录、测试日志和报告。要保留旧结果时请先另存派生目录及对应报告。脚本会使用原工作区的绝对路径，迁移位置后需重新生成编译记录。本机为 Intel Mac，使用 Command Line Tools 的 Apple Clang 17、MacPorts 的 OpenSSL 和 Zstd、Python 3.14、项目自带的虚拟环境、dtc 1.8.1 及本地 NDK 的 LLVM 工具。没有完整 iPhoneOS SDK。

```sh
cd "${PLR_PROJECT_ROOT:-$(pwd)}"
umask 077
export PYTHONDONTWRITEBYTECODE=1 GIT_ALLOW_PROTOCOL=file GIT_NO_LAZY_FETCH=1
unset PYTHONOPTIMIZE
ulimit -c 0
python3 work/xnu-build/verify.py
```

保留 `work/xnu-build/root`、`work/xnu-build/build/obj-bcm`、`work/xnu-build/build/audit-bcm`、独立 RELEASE 树、`work/root-src` 和本地 Git 对象。以下步骤依赖这些输入。命令失败时先查看该项日志，后续报告可能仍属于旧的一轮。不要删掉已有打包报告来强制重打。

## 3　板级配置、协议与固件模块

```sh
python3 scripts/profile.py
bash scripts/build-diagnostic.sh
work/venv/bin/python scripts/test-diagnostic.py
bash scripts/build-objects.sh
bash scripts/test-touch.sh
bash work/uefi-dev/verify.sh
bash work/uefi-dev/checkpoint/verify.sh
```

[板级示例](../src/plr110/board.toml)只用于离线对照。GPU 汇编会读取本地采集的固件。两条固件验证脚本分别重建[诊断驱动与独立 FFS](../work/uefi-dev/README.md)和[内存日志](../work/uefi-dev/checkpoint/README.md)。模拟器可读模块私有内存，实机外部读回仍待验证。

## 4　根盘、Data 与主机接收

```sh
make -C work/board/ramroot/host verify all archive
python3 scripts/pack-local.py
python3 scripts/make-root-plan.py
bash scripts/root-compile.sh
bash scripts/test-segments.sh
bash scripts/test-requests.sh
bash work/data-seed/test.sh
bash scripts/test-staging.sh
python3 scripts/placement.py
```

打包工具发现已有报告时复开对应归档，首次创建才执行压缩和打包时的全量对照。分段测试重新对照原始卷。接收测试会在内存中写入约 8 GiB，模拟完毕释放。请串行运行两种压缩级别的接收测试。[Data 说明](../work/data-seed/README.md)区分原厂模板、首次制种和独立回读。本次使用已核验的种子，避免生成不同的卷 UUID。容量以[扣除保留区的预算](MEMORY.md)为准。

## 5　驱动、内核对照与第二种压缩级别

```sh
bash scripts/io-compile.sh
python3 scripts/build-storage-bcm.py
python3 work/xnu-build/integration.py
bash scripts/run-compact.sh
python3 scripts/closure.py
python3 scripts/strict-diff.py
python3 scripts/build-storage-bcm.py --compact --release
python3 scripts/link-ledger.py
bash work/display-abi/run.sh
python3 scripts/write-audit.py
bash scripts/check-offline.sh --full
```

- `io-compile.sh` 读取 IOStorageFamily-323 和 XNU 安装头，运行方法签名对照。组合使用原 4 KiB 的编译参数。另可在 `run-compact.sh` 前运行 `bash scripts/sample-compression.sh` 比较分层样本。第 15 档使用独立归档，会重新执行分段、接收与预算。
- [内核构建报告](../work/xnu-build/REPORT.md)说明源码、生成头和上游补丁的选择。[RELEASE 对照](../work/xnu-build/build/release-trial/REPORT.md)使用独立输出。诊断头只供编译分析，保留未定义的外部接口。严格链接失败的对照结果可从[缺口清单](link-ledger.json)和[链接日志](../builds/iokit/bcm4k-compact-release/three.strict.log)查看。
- [显示与触控](../work/display-abi/README.md)使用主机像素和模拟报告。[写入核查](SAFETY.md)列出静态源码及导入符号核对的边界。

## 6　可选的独立 XNU 编译

```sh
bash work/xnu-build/replay.sh
```

脚本会在 `work/xnu-build/build/replay.*` 新建隔离目录，使用现有源码、DTB、三卷输入重新生成 4 KiB DEVELOPMENT 对照。原 make 预期在 status、vm_shared_region、vm_shared_region_pager 和 sysctl 四个对象上失败。重放脚本会比对失败集合、页表、部分链接和未解析清单。完整对象含时间与路径。可查看[原两次重建的代码节对比](../work/xnu-build/build/compare.json)。

## 7　实机边界

上述流程不验证手机内存的实际归属、固件是否零写盘、可用的内核入口、APFS 挂载、SpringBoard 或回退。任何后续实机操作仍须先核对[风险与授权条件](SAFETY.md)。现场 `abl` 和 `init_boot` 有差异。两份 efisp 位于同一台 Mac，不含用户数据。
