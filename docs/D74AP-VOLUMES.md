# 从 iPhone15,3 的 22G100 恢复包到可用的两份 APFS 卷

只有 IPSW、需要在新克隆生成 Data、压缩归档、分段表和 PMGR/Watchdog 规格时，
继续阅读[本地生成工具与待办](D74AP-TOOLKIT.md)。历史批次与静态审查范围见
[Git 与 APFS 交付审查](GIT-APFS-AUDIT.md)。

**本项目保留了 R55 使用的两份原始 APFS 镜像、两套压缩归档以及 38 个传输文件。** 它们由本机从同一份 iPhone15,3 正式 IPSW 制作。仓库仅提供源码、索引摘要和核对办法。新克隆不会带上 Apple 镜像、本机密钥、Data、传输文件或设备记录。

## 先判断手头有什么

| 现有材料 | 下一步 |
| --- | --- |
| 能访问原工作区 | 直接使用 `packages/d74ap/ipsw/22G100/OS.raw.dmg` 和 `SystemOS.raw.dmg`。两份合计 12,463,374,336 字节 |
| 只有 R55 的 38 个 `Vxx.BIN` 文件 | 用下方的 `--restore`，还原结果已经与原始两卷全量核对 |
| 有一对匹配的 `root.zst` | 归档是带帧索引的 Zstandard 数据。先查看 `work/island/compact-{SystemOS,OS}.json` 确认卷名，分别解包后核对两卷。保留配套 `root.vroot` 供引导使用 |
| 只有本机合法取得的 IPSW | 按下文选择 D74AP 的两个系统组件，使用正常的恢复镜像读取流程导出，再验证 |
| 只有 `boot.img` 或 GitHub 源码 | 还需要自己准备系统卷。约 185 MB 的启动镜像只带引导、内核和附加包，系统卷按单独的内存传输表供给 |

**只读检查**用 Python 3.11 或更高版本，在仓库根目录运行。命令不连接手机、不挂载磁盘，也不修改原始文件。完整检查会顺序读取几十 GB。

```sh
python3 -B tools/check-d74-volumes.py --raw
python3 -B tools/check-d74-volumes.py --ipsw --raw --media --plan work/fw-d74/out/media.json
```

`--raw`、`--media`、`--ipsw` 可以分别指定目录、目录和文件。只读检查不依赖构建树。工具会校验两个文件的长度、完整 SHA-256、原始容器 NXSB、4096 字节块、两个卷中的 SystemVersion.plist、OS 的设置应用入口和 SystemOS 的 arm64e dyld 缓存 UUID。有 `--ipsw` 时还核对整包 SHA-256、产品与板型、组件路径和两份明文镜像的 BuildManifest SHA-384。

## 从 R55 传输分段恢复

R55 标签中的 [serve.py](../work/full74/serve.py) 和 [PlrSpecs.inc](../work/full74/fw/PlrSpecs.inc) 固定了每个槽的长度和摘要。分段目录为 `work/fw-d74/out/media/PLR110/`。只需要把完整的 38 个文件放在一个目录里，无需带走本地私钥。已有分段时优先走这条路。

```sh
# 需要 zstd 命令。输出目录必须不存在，父目录需已存在且有超过 12.5 GB 可用空间。
python3 -B tools/check-d74-volumes.py --media work/fw-d74/out/media/PLR110 \
    --restore work/d74ap-recovered
python3 -B tools/check-d74-volumes.py --raw work/d74ap-recovered
```

指定 `--media` 时先校验全部 38 份，包括不参与解压的索引和证明文件。还原使用独立的临时目录，两份输出的摘要和内容均通过后才写入新目录。该命令只恢复系统卷，不会恢复私钥、生成新 Data 或更改当前打包状态。原工作区中可以另加 `--plan work/fw-d74/out/media.json` 核对本机清单。

| 文件 | 语义 | 恢复原始 APFS 时的处理 |
| --- | --- | --- |
| V00 | 本地空白 Data 种子 `packages/d74ap/data/data.dbr` | 排除 |
| V01、V02 | SystemOS 的 Zstd 尾部索引、VerifiedRoot 证明 | 排除 |
| V03–V08 | SystemOS 的 6 段数据帧 | 按槽号依次解压为 `SystemOS.raw.dmg` |
| V09、V10 | OS 的 Zstd 尾部索引、VerifiedRoot 证明 | 排除 |
| V11–V37 | OS 的 27 段数据帧 | 按槽号依次解压为 `OS.raw.dmg` |

不要直接拼接 V00–V37。压缩归档内索引放在数据帧之后，而传输顺序先发送索引和证明。两个卷在链路上的顺序是 SystemOS、OS。另有两个仅分配内存的工作区，所以 38 个传输文件对应 40 个内存范围。

## 从 IPSW 导出时的核对顺序

1. 指定本地 `packages/iPhone15,3_18.6.2_22G100_Restore.ipsw`。文件大小为 9,312,270,690 字节，SHA-256 为 `3dfd375a04461c8daf75f8ff2157f9da385864d3cf1e978c1ce9678188295f8c`。先执行 `python3 -B tools/check-d74-volumes.py --ipsw`。这个检查仅核验归档与组件选择。
2. 在 BuildManifest.plist 中选 `iPhone15,3`、`18.6.2`、`22G100`、`DeviceClass=d74ap`、`ApChipID=0x8120`、`ApBoardID=0x0e`、`RestoreBehavior=Erase`。最后一项是归档中用于选择完整系统的元数据字段。全流程没有抹除、恢复手机或写分区的步骤。
3. 当时通过 UniXNU 的 `unixnu.ipsw.Ipsw` 读取本地包，用 `member` 选条目、`extract` 核验输入、`disk_image` 取得正常解包后的磁盘映像。使用合法可读取的原厂输入，普通 AEA 读取组件可能需要联网。遇到授权或解包错误时停止并排查输入。不能把 AEA 文件直接改名为 DMG。
4. 使用 `unixnu.udif.Image` 判断普通磁盘映像是否已经是原始容器。这一版两份明文 DMG 均为原始 APFS，所以本机把编号 DMG 与对应的 `*.raw.dmg` 建立了硬链接。同一对名字指向同一 inode，切勿编辑原文件。若是带 UDIF 分块的其他输入，需先将数据区转换为原始映像并检查长度。最终必须匹配下表的 D74AP 摘要。
5. 对已取得的 D74AP 明文 DMG，可以在新目录用下面的方法确认容器。完成后，系统构建脚本期望在 `packages/d74ap/ipsw/22G100/` 找到两个 `*.raw.dmg`。输出目录有旧文件时请先核对，不要覆盖。

```sh
# 仅适用于已经正常导出的这两份明文 DMG。这里用独立拷贝保护已有文件。
(
  set -eu
  src=packages/d74ap/ipsw/22G100
  dest=work/d74ap-raw-check
  mkdir -m 700 "$dest"
  cp "$src/043-19426-102.dmg" "$dest/OS.raw.dmg"
  cp "$src/043-19185-102.dmg" "$dest/SystemOS.raw.dmg"
  python3 -B tools/check-d74-volumes.py --ipsw --raw "$dest"
)
```

| 卷 | BuildManifest 组件和包内文件 | 原始字节数 | 原始 APFS SHA-256 |
| --- | --- | ---: | --- |
| OS | `OS` · `043-19426-102.dmg.aea` | 8,170,504,192 | `7c71d87a4b9c83ee759b9c62868483e7aa48645c6805146f6659e0c20bfe5834` |
| SystemOS | `Cryptex1,SystemOS` · `043-19185-102.dmg.aea` | 4,292,870,144 | `b430f1abd2a44657dd54b7f3ec5a23603a69692f66fa8f7c9489602a768fda8a` |

卷名应为 `CrystalG22G100.D74OS` 和 `CrystalG22G100.D74SystemCryptex`。共享缓存 UUID 是 `F4396C50-3779-3662-AFFA-0D6FA3E22FD5`。在本版本中，BuildManifest 两个组件的 Digest 对应明文 DMG。直接对 AEA 外层计算 SHA-384 会得到不同值。同一系统版本的 D64AP 映像也不能混用。

## 如何制成当前分段

历史流程依次为导出并校验、VerifiedRoot 生成与全卷回读、可寻址压缩、独立空白 Data 模板、生成分段表及固件表、落地为只读文件。

- `work/island/{audit,volumes}.py` 核对 IPSW、组件、设备型号、APFS 超级块和哈希。早期脚本引用旧工作树及 D64AP 对照文件，只用来解释原始流程。
- `work/island/pack.py` 为未修改的原始卷生成本地 VerifiedRoot 证明。使用 128 KiB 的独立帧和 Zstd 级别 15，经过全量回读及每卷 2,048 次随机读取。原工作区中 SystemOS 位于 `packages/d74ap/ramroot/RAM-JaBD9e/`，OS 位于 `packages/d74ap/ramroot/RAM-SQVDRq/`。目录名随机，不可作为跨工作区匹配条件。
- `work/island/data.py` 从同一 OS 建立空白可写 RAM Data。原始 iOS 用户数据不参与。两份原始卷的只读审查不依赖 Data。
- `work/island/plan.py` 在完整帧边界切分，每段最多 256 MiB，生成 `segments.json`、`memory.json` 和仅限本机的 `host/plans.c`。不要直接运行旧 `scripts/make-root-plan.py` 或 `scripts/pack-compact.py` 来重建 D74AP，它们默认使用另一套供体路径。
- `work/fw-d74/media.py` 使用同批次的数据生成 `media.json`、`PlrSpecs.inc` 和 `media/PLR110/V00.BIN` 至 `V37.BIN`。此批总长 8,659,980,407 字节，共 8,262 个 USB 读取块。清单 SHA-256 为 `9276b7e2d0e4270c4e24400727a27646450c29f0438ef4e12063cc16be58beb0`。
- 新工作区若自行生成本地策略、Data 或分段，须配套重建内核使用的卷表、固件槽表和主机清单，再复核。原批次的严格核验工具会拒绝不同的证明、Data 或压缩结果，即使解包后的原始 APFS 相同。不要移除摘要检查或把新的传输文件混入现有启动归档。

## 证据边界

核对了 R55 `ff75e2b91b4fc9db`、R56+ `f32ca18d2e079845` 及 R57 `6e1ef5e93d214c36` 的归档，三者的传输清单和 DarwinBoot 摘要一致。R55 与 R56+ 的真实回执可对应到镜像、内核与日志，R55 日志第 219、261、275、276 行分别记录根卷、SystemOS、Data 和共享缓存。此次在主机从 38 个文件重新导出两份原始卷，逐个核对摘要并只读访问文件系统。没有在 macOS 上实时挂载，也没有启动手机。R57 仍待实机验收。

相关源码包括 [只读核验和恢复](../tools/check-d74-volumes.py)、[APFS 读取器](../port-full74/device/scripts/plr_apfs_ro.py) 和 [主机传输表](../work/full74/fw/PlrSpecs.inc)。历史目录及私有产物均以本机相对路径表示。
