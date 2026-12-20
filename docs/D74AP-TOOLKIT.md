# D74AP 22G100 本地生成与接手清单

本补充包应用到 Ace6T-iOS18 的 eb19d86 或兼容版本。先读 [历史卷说明](D74AP-VOLUMES.md)。只使用独立的新克隆，避免覆盖旧版。无需 R55 分段、D64AP IPSW 或手机。不要提交 packages、私钥、工作目录或生成的镜像。

## macOS 主机

使用 Python 3.11+，不要加 -O。准备 Xcode CLT、MacPorts /opt/local 下的 OpenSSL 和 zstd、macOS 自带的 aea、compression_tool、sandbox-exec、fsck_apfs、hdiutil。将 blacktop/ipsw 放在 PATH 或 work/bin/ipsw，本机使用 3.1.761。选择本地 APFS 工作盘，预留完整 IPSW、缓存、双卷、Data 和分段空间，建议 60 GiB 以上。下列命令从仓库根目录执行。

```sh
set -eu
umask 077
python3 -B tools/d74ap/deps.py --apply
mkdir -p packages
# 将已取得的 iPhone15,3_18.6.2_22G100_Restore.ipsw 放在 packages/ 下
python3 -B tools/d74ap/prepare.py images
python3 -B tools/check-d74-volumes.py --raw
python3 -B tools/d74ap/prepare.py abi
```

deps.py 按 deps/manifest.json 拉取八个固定版本，含默认 bootstrap 会略过的 RamBlock 和 ShengUfs。恢复 host/vendor 的九份文件和许可证，安装 abi/ 中三份仅限该 kernelcache 的 HID、显示和 fileset 表。已有不同版本时停止。

历史入口为 work/island/audit.py 和 volumes.py。本包改用 work/ios18/ci 下固定的 UniXNU 13774047。核对整包和 BuildManifest 的 D74AP 身份，Ipsw.extract 取出 OS 的 043-19426-102.dmg.aea 和 Cryptex1,SystemOS 的 043-19185-102.dmg.aea。Ipsw.disk_image 使用正常的 ipsw 与 macOS AEA 流程，首次读取可能需要网络和有效授权，失败时停止。Digest 对照明文 DMG 的 SHA-384。udif.Image 检查后这两份均为原始 APFS，用硬链接产生 packages/d74ap/ipsw/22G100/{OS,SystemOS}.raw.dmg，禁止修改任一名字。hdiutil convert 仅用于有分块的其他情况。核对整卷 SHA-256、长度、块大小及唯一 UUID，见 [inputs.json](../tools/d74ap/inputs.json)。

## Data 与分段

历史 work/data-seed/seed.py 源文件 SHA-256 为 a1d297249797797449d61e1f2b83029d47668456c7bac3cc3578979c80442aed。已将当时 D74AP 的参数替换固化到 data.py。下列 7zz 源码与 Intel Mac 构建复核过。ARM Mac 可以尝试 cmpl_mac_arm64.mak，未在该架构验证。

```sh
set -eu
mkdir -p work/data-seed/src
curl -fLsS https://distfiles.macports.org/7zip/7z2606-src.tar.xz -o work/data-seed/src.tar.xz
echo 'a4e374c8f864f51df48c2cfd0e1413ec3b2ea030deae852d6a655402ebb61ac4  work/data-seed/src.tar.xz' | shasum -a 256 -c -
tar -xf work/data-seed/src.tar.xz -C work/data-seed/src
bundle=work/data-seed/src/CPP/7zip/Bundles/Alone2
make -j3 -C "$bundle" -f ../../cmpl_mac_x64.mak DISABLE_RAR_COMPRESS=1 O=_o
export SEVEN="$PWD/$bundle/_o/7zz"
"$SEVEN" i | grep -i APFS
python3 -B tools/d74ap/prepare.py data
python3 -B tools/d74ap/prepare.py pack
python3 -B tools/d74ap/prepare.py plan --stage
python3 -B tools/d74ap/verify.py
```

在新克隆准备好依赖、IPSW 和 SEVEN 后，也可直接运行一次 `python3 -B tools/d74ap/prepare.py all --stage`。不要和逐步命令重复运行。

1. 只读提取 OS 的 private/var 模板，排除 15513 条 staged_system_apps。新建区分大小写的 2 GiB APFS Data，恢复模板属主，fsck_apfs -n、227 项模板和 41 个文件回读。DarwinBoot packed_ramdisk.py 生成 packages/d74ap/data/data.dbr，校验 DBRDISK1、逻辑哈希和临时配置的 UUID 正反例。不读取个人数据。
2. pack.py 在本机生成独立的 VerifiedRoot 所有者密钥，校验 4 KiB 块表。编译 host 打包器与读取器，以 Zstandard 15 级按 128 KiB 独立帧生成 root.zst 和 root.vroot。打包流程要求整卷顺读和每卷 2048 次随机读。私钥留在本机。
3. plan.py 适配仓库内原先默认 D64AP 的 scripts/make-root-plan.py，按完整帧切分，每段至多 256 MiB。work/island 下生成 segments.json、memory.json、host/plans.c 和 driver/PlrVolatileInput.hpp。media.py 生成 work/fw-d74/out 下的 media.json、Relative.inc 和 PlrSpecs.inc。--stage 额外生成 media/PLR110/V00.BIN 到 V37.BIN，逐件校验。V00 为 Data，V01–02 为 SystemOS 索引和证明，V03–08 为其帧，V09–10 为 OS 索引和证明，V11–37 为其帧。另两处 RAM 工作区不传输。

## PMGR 和 Watchdog

contract.py 和 provider.py 使用 XnuPrelink 34c8064 读取 D74AP kernelcache，输出 work/full74/evidence 下的 pmgr-122817/d74ap.json 与 watchdog-081645/provider.json。prepare.py abi 核对 [电源适配脚本](../port-full74/device/scripts/build-plr-power.py) 固定的两个摘要。PMGR 有 350 个槽，平台字读写槽 323/324。AppleARMIODevice 大小 216，178 个槽，时钟槽 170。[Watchdog](../port-full74/device/package/PlrWatchdog.cpp) 沿用 Apple 服务与策略，板端提供 RAM 软件外设。没有映射 SM8845 实体看门狗，无法据此断言软重启解决。

## 复核与待办

### 恢复两个固定的开源构建输入

以下脚本只接收本地归档，先核对完整 SHA-256，再生成或安装新文件；已有内容
不同时拒绝覆盖，不访问手机。Zstd 解码器保留上游许可证，将三个 `limits.h`
包含改为内核的 `machine/limits.h` 后，最终摘要必须与历史输入一致。

```sh
mkdir -p work/source-archives
curl -fLsS https://codeload.github.com/facebook/zstd/tar.gz/refs/tags/v1.5.7 -o work/source-archives/zstd.tar.gz
python3 -B tools/d74ap/auxiliary.py zstd work/source-archives/zstd.tar.gz
curl -fLsS https://codeload.github.com/ljhhkx529/QcomXnuUsbDebug/tar.gz/de6d7548cf85f7c4f10eee3d6936790eb30bf97d -o work/source-archives/usb.tar.gz
python3 -B tools/d74ap/auxiliary.py usb work/source-archives/usb.tar.gz
```

Zstd 源归档 SHA-256 为 `37d7284556b20954e56e1ca85b80226768902e2edabd3b649e9e72c0c9012ee3`。
已在独立克隆从这份归档生成历史解码器，摘要为
`652988cba1558b40363a2919fa87ec3c7871de0d0c8eb19978f273a1b1ede91b`。
USB 源归档摘要为 `244cd899dc6270c5dc868b24a6cd6244aba0ad8f27008184be840ca46a95a844`。

### 整包仍需要的参考内核

`plr-reference.sh` 读取 `work/island/fileset-reference/` 的三件文件。它们来自
独立的 XNU RELEASE 对照构建，不来自 IPSW 解包；仅有 IPSW 的卷生成流程不需要它们。
参考 Mach-O 摘要固定为 `612be90323a0bf505071086849c3280a316a1d0e78a09d33c0a700b9701f818e`。
上游 `work/ios18/ci/scripts/build-fileset-release-reference.py --tree PREPARED_TREE --lto`
需要已准备的 XNU、SDK、corecrypto 和平台库构建树；项目的
`port-full74/device/scripts/plr-kpi-reference.py` 进一步保留公开导出，生成
`comparison.json`、`public-kpi.exp` 和 `mach.release.bcm2837.public.noctf`。
后者是历史固定参考的来源，归档时使用上述固定文件名。
当前尚未在空白树重建该参考并匹配摘要；不要以任意参考文件替代或取消摘要检查。

- 已在隔离副本核对整包、六个成员、缓存的明文双卷、APFS 内容及两份 ABI 摘要。重编 7zz、pack74 和 read74。历史两卷各完成 2048 次随机读。历史输入重建的 segments.json、media.json、PlrSpecs.inc 和 Data 头逐字节相同。新 Data 通过 fsck、回读和 UUID 校验，配合历史系统压缩包生成并复查 38 件，共 8659980407 字节。
- 后续独立克隆验证已经从唯一的完整 IPSW 重新提取六组件，通过正常 AEA 工具流程首次导出两卷，未带入旧明文卷或压缩缓存。两卷完整摘要、APFS 扫描和两份 ABI 均通过。重新生成 Data，通过 fsck、227 项模板、41 个文件回读和 UUID 绑定正反例。生成全新本地所有者策略，两卷分别完成完整 15 级压缩、全卷回读和 2048 次随机读。主机压缩库为 Zstd 1.6.0；内核单文件解码器来自固定的 1.5.7 源码，两者版本须分开记录。以上是主机验证，没有新批次实机验收。
- `python3 -B tools/tests/d74ap/test-guards.py` 检查中断后的 images/pack 输出拒绝，以及 work、packages 和子目录符号链接拒绝；测试确认原有哨兵文件未变。新生成批次用 `tools/d74ap/verify.py` 逐件核对 38 份只读文件，再流式解压为两份固定摘要的原始系统卷，不落地另一份大镜像。该工具不替代历史 R55 核验器，也不验证已编译固件或内核。
- 新 Data 的 UUID、哈希和本地策略会变化。必须配套审查卷头、plans.c、PlrVolumeMap.c、固件 PlrSpecs.inc、serve.py 的 EXPECTED_PLAN/TOTAL、verify.py、内核和固件重建。原 R55 固定清单不能验收新批次，禁止删除校验或混入旧归档。
- 完整主包另查 [依赖表](DEPENDENCIES.md)。Zstd 解码器和 USB 源归档已由上述 auxiliary.py 恢复并核验。plr-reference.sh 固定的 fileset-reference 三件、nuwa-locked、Mu/EDK2、dtc、mtools、原厂板级输入仍需准备；PMGR/Watchdog 规格重建通过，不等于适配模块已在空白环境编译链接通过。历史材料提到的 `work/full74/verify.py` 在当前主线和原工作区均不存在，不能把它作为已交付构建入口。大镜像、三方二进制、设备记录和本地密钥均不在包内。
