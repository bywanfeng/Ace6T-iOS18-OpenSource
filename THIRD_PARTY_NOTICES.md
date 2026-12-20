# Third-Party Notices

Unless a file specifies another SPDX identifier, repository-authored code,
patches, configs, and scripts are licensed under **BSD-2-Clause-Patent**
(see [LICENSE](LICENSE)).

## MIT-Licensed Files in This Repository

The following files carry `SPDX-License-Identifier: MIT`:

- `port-full74/device/package/PlrSpiDomain.c`
- `port-full74/device/package/PlrSpiDomain.h`
- `port-full74/device/package/PlrUsbLog.c`
- `port-full74/device/package/PlrUsbSoc.h`
- `work/full74/fw/Digest.cpp`
- `work/full74/xnuusb.py` (derived from `QcomXnuUsbDebug`, `de6d7548`)

## Adapted / Referenced Upstream Projects (Not Vendored)

Pinned commits are recorded in [`deps/manifest.json`](deps/manifest.json) and
documented in [`docs/DEPENDENCIES.md`](docs/DEPENDENCIES.md):

- **UniXNU / UniXNU** (`137740473de6ce9026484f69eb3c5d1703cf77ee`) — BSD-2-Clause-Patent
- **UniXNU / XnuPrelink**, **VerifiedRoot**, **ArmCpu**, **ArmDTPlatform**,
  **QcomGeniSpi**, **GopFramebuffer**, **AppleKeyStoreState**, **SoftwareAES**,
  **AdrenoMetal**, **ArmSmmu4K**, **DarwinBoot**, **ShengHidInput**
- **zhangxucheng018 / UniXNU-ace6t** (`f40f949963b5e7e9f4622ce301a36cda573add6f`) — A829 GMU/SMMU backend & ArmCpu IPI patch
- **zhangxucheng018 / UniXNU-ace6t-ios27** (`a92ee1d81f45e6dbebe28abe8bc8429e75587d9c`) — S3910 touch driver, `Ace6tBootPrefs.c` reference, and 12-slot A829 UserClient adaptations in `port-full74/device/package/PlrA829UserClient.cpp` and `NativeAdrenoABI.h`
- **pubglite55 / UniXNU-nuwa** (`d82fc195e22df547770e56ae16648db91c1be429`) — prelink overlay and union patch (`port-full74/device/patches/xnu/nuwa-Union.LICENSE`)

## R57 source adaptations

- [UniXNU-nuwa at 3a90d559](https://github.com/pubglite55/UniXNU-nuwa/tree/3a90d559b9b390a7382b094af158eec246d3623c) supplies five arm64/arm64e patches, four nuwa-prefixed XNU patches, the Wi-Fi association event, an adaptation of native-text-fixup and the two upstream AdrenoMetal patches. Its source also informs the QRTR, Wi-Fi, camera and logging adapters. See the [BSD-2-Clause-Patent notice](port-full74/device/patches/xnu/nuwa-Union.LICENSE).
- [AdrenoMetal bfb49d4](https://github.com/UniXNU/AdrenoMetal/tree/bfb49d4e7230e03898a51dea0d51c2ba79e69645) supplies plugin context for the D74 patch. See its [MIT license](port-full74/device/patches/adrenometal/AdrenoMetal.LICENSE). The board's NativeAdrenoABI.h also carries MIT attribution.
- The local calibration exporter uses [AudioReach graphservices fd23d3f6](https://github.com/AudioReach/audioreach-graphservices/tree/fd23d3f6eb060943ba637c819735cfc4f8d47934). Its checkout and device calibration stay outside this repository.

## R59 Pong protocol adaptations

The R59 QRTR adapters reference Chengdong-Yu/pong-baseband at
`817a2854bec6dad7a70ad6456dac1ad3274ca345`. The fixed upstream QRTR source is
staged locally by `port-full74/device/scripts/plr_mpss_pong.py`; it is not vendored
here. See the retained [BSD-2-Clause-Patent notice](docs/R59-Pong-LICENSE.txt)
and [integration boundaries](docs/R59-QRTR.md). The original ABM service was used
only for isolated link checks and is not installed in the candidate.

## Material NOT Redistributed

This repository intentionally excludes and does **not** redistribute:

- Apple proprietary software and firmware: IPSW images, `kernelcache`, trustcache
  bundles, cryptex/OS DMGs, dyld shared cache, or packed Data seeds.
- Apple OSS sources under APSL-2.0 or other licenses (`xnu`, `IOStorageFamily`,
  `IOHIDFamily`, `libplatform`, `libdispatch`, `AvailabilityVersions`,
  `libpthread`, `corecrypto-2023`). Fetch them directly via
  `tools/bootstrap-deps.py`.
- Qualcomm / OnePlus proprietary firmware and device backups (`gen80900_*`,
  ColorOS partitions, `efisp.img`, raw device trees/serials/logs/photos).
- Mesa / `metal2vulkan` Turnip Stage-2 sources.
