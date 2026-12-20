# 上游源码索引

本表从 `deps/manifest.json` 提取固定版本。路径用于本地获取上游依赖，不表示这些源码已包含在公开仓库。具体改编文件见 README 与 THIRD_PARTY_NOTICES.md。

| 本地依赖路径 | 上游固定版本 | 用途 |
| --- | --- | --- |
| `work/board/pinned/Adreno740` | [6fa7bae2a5b3](https://github.com/UniXNU/Adreno740/tree/6fa7bae2a5b3b523e790eb3e0348af4d98969e4d) | Referenced directly by tracked build script. |
| `work/board/pinned/AdrenoMetal` | [da7aedd827df](https://github.com/UniXNU/AdrenoMetal/tree/da7aedd827dfdb581eac041615c45cc1cd5e71db) |  |
| `work/board/pinned/ArmCpu` | [ca5f76394a92](https://github.com/UniXNU/ArmCpu/tree/ca5f76394a928e8055afa69af9ae5d183b77bda9) |  |
| `work/board/pinned/ArmSmmu4K` | [83969cd87450](https://github.com/UniXNU/ArmSmmu4K/tree/83969cd874503e65997ff7639f7dcf3d0a92cd17) | SMMU 4 KiB page-table builder |
| `work/board/pinned/DarwinBoot` | [98f528dd3c36](https://github.com/UniXNU/DarwinBoot/tree/98f528dd3c367c22de8635254494b52a0d67e343) | EFI loader commit pinned by loader.json |
| `work/board/pinned/GopFramebuffer` | [e47c1b8de169](https://github.com/UniXNU/GopFramebuffer/tree/e47c1b8de169cd2bd0b885c7d85e433010e3cdf2) |  |
| `work/board/pinned/RamBlock` | [4be2d7eb05ef](https://github.com/UniXNU/RamBlock/tree/4be2d7eb05ef5a98126c91e0302c149140c0e3e1) | SparseDisk.h source for the RAM volume vendor staging directory |
| `work/board/pinned/ShengHidInput` | [114061452959](https://github.com/UniXNU/ShengHidInput/tree/114061452959a547aaa08f9ca5aa54033394ca2f) | HID digitizer report descriptor |
| `work/board/pinned/ShengUfs` | [c0da442d4ff7](https://github.com/UniXNU/ShengUfs/tree/c0da442d4ff7fe8c10075dc9b9f802ec8eaf99f9) | RootPublication.h source for the RAM volume vendor staging directory |
| `work/board/pinned/UniXNU-ace6t` | [f40f949963b5](https://github.com/zhangxucheng018/UniXNU-ace6t/tree/f40f949963b5e7e9f4622ce301a36cda573add6f) | A829 GMU/SMMU backend & ArmCpu IPI patch source |
| `work/board/pinned/UniXNU-ace6t-ios27` | [a92ee1d81f45](https://github.com/zhangxucheng018/UniXNU-ace6t-ios27/tree/a92ee1d81f45e6dbebe28abe8bc8429e75587d9c) | S3910 touch driver & reference for 12-slot A829 UserClient |
| `work/board/pinned/VirtioMmioBlock` | [4e1013eb8c45](https://github.com/UniXNU/VirtioMmioBlock/tree/4e1013eb8c45077b57f8d38d61b389fe899ea1c3) |  |
| `work/board/pinned/XnuPrelink` | [8f4f38665457](https://github.com/UniXNU/XnuPrelink/tree/8f4f3866545727e2dc3d2c8cb60f8a87a9539c12) |  |
| `work/board/ramroot/VerifiedRoot` | [974f043d0c71](https://github.com/UniXNU/VerifiedRoot/tree/974f043d0c71ba2e60331483a41c6c6d35274ee3) | kit:VerifiedRoot pinned by port-full74/inputs.json |
| `work/full74/vendor/qualcomm/extra` | [dc47a55a6f84](https://github.com/qualcomm/edk2-qualcomm-extra/tree/dc47a55a6f84f6c3b94356c5a44bc248ff9c0174) |  |
| `work/ios18/AdrenoMetal-bfb49d4` | [bfb49d4e7230](https://github.com/UniXNU/AdrenoMetal/tree/bfb49d4e7230e03898a51dea0d51c2ba79e69645) | OriginalAcceleratorABI.h & NativeOfflineAccelerator.cpp (22G100) |
| `work/ios18/AppleKeyStoreState-309cf58` | [309cf58559f4](https://github.com/UniXNU/AppleKeyStoreState/tree/309cf58559f4671cc8541c9375440801a698c671) | driver:AppleKeyStoreState pinned by port-full74/inputs.json |
| `work/ios18/Ath12kWifi-61c3fac` | [61c3fac122cc](https://github.com/UniXNU/Ath12kWifi/tree/61c3fac122ccfdc54c4adc70eae93c545918928c) |  |
| `work/ios18/GopFramebuffer-2bb3503` | [2bb3503f0d62](https://github.com/UniXNU/GopFramebuffer/tree/2bb3503f0d6206a14011abe5104448e82700f19d) |  |
| `work/ios18/GopFramebuffer-96c1834` | [96c183498769](https://github.com/UniXNU/GopFramebuffer/tree/96c183498769aadd9af774ee71588570afb9b5e3) | NativeGOPWire.h and NativeHalfCodes.h for the R57 Metal plugin |
| `work/ios18/QcomDwc3-d4e96f3` | [d4e96f322ed9](https://github.com/UniXNU/QcomDwc3/tree/d4e96f322ed9cbf32845d08db6da24e09bb77ca8) |  |
| `work/ios18/RamBlock-00a6e5d` | [00a6e5dd6bb1](https://github.com/UniXNU/RamBlock/tree/00a6e5dd6bb1709e817e13daec7986308cfb6d0f) | Referenced directly by tracked build script. |
| `work/ios18/ShengUfs-9d527ae` | [9d527ae1a8d3](https://github.com/UniXNU/ShengUfs/tree/9d527ae1a8d36a7ff210f9f4c9b429549c34c991) |  |
| `work/ios18/SoftwareAES-e060206` | [e060206f9128](https://github.com/UniXNU/SoftwareAES/tree/e060206f9128b40569edf12b46991828fa4633d3) | driver:SoftwareAES pinned by port-full74/inputs.json |
| `work/ios18/XnuPrelink-34c8064` | [34c80648e10b](https://github.com/UniXNU/XnuPrelink/tree/34c80648e10bb08c13c44502e165fab37342049f) | kit:XnuPrelink pinned by port-full74/inputs.json |
| `work/ios18/XnuPrelink-cece654` | [cece654a0d2e](https://github.com/UniXNU/XnuPrelink/tree/cece654a0d2eb258acd6ec0d221ff0ccf7a47b64) |  |
| `work/ios18/ci` | [137740473de6](https://github.com/UniXNU/UniXNU/tree/137740473de6ce9026484f69eb3c5d1703cf77ee) | UniXNU main framework pinned by port-full74/build.py & payload.py |
| `work/ios18/nuwa` | [3a90d559b9b3](https://github.com/pubglite55/UniXNU-nuwa/tree/3a90d559b9b390a7382b094af158eec246d3623c) | 22G100 Wi-Fi, QRTR, camera HAL and fuxi-logdump source (separate from nuwa-locked) |
| `work/ios18/nuwa-locked` | [d82fc195e22d](https://github.com/pubglite55/UniXNU-nuwa/tree/d82fc195e22df547770e56ae16648db91c1be429) | prelink overlay, ShengPlatformPower, SoftwareAesProbe, legacy display generator |
| `work/ios18/nuwa-pass` | [f495a78f91e8](https://github.com/pubglite55/UniXNU-nuwa/tree/f495a78f91e84aa153f0cc1c46eca5f2ddcbb7f0) |  |
| `work/ios18/raphael` | [0bab83ab2b8e](https://github.com/Gsjsjzhznsz/UniXNU-raphael-iOS18-K20Pro/tree/0bab83ab2b8e2c98cd587ac88e3156cfe7f60b20) |  |
| `work/ios18/sm8550` | [2dc650ca76ae](https://github.com/UniXNU/UniXNU-sm8550-common/tree/2dc650ca76ae38715cd0712e60a44b14fe251745) |  |
| `work/ios18/upstream` | [46e733132a52](https://github.com/UniXNU/UniXNU/tree/46e733132a52b16fb92f12802cfbe244814e6f2b) |  |
| `work/ios18/xnu` | [43a90889846e](https://github.com/apple-oss-distributions/xnu/tree/43a90889846e00bfb5cf1d255cdc0a701a1e05a4) | refer:xnu (xnu-11417.140.69) pinned by port-full74/inputs.json |
| `work/ram/src` | [bf6106be4926](https://github.com/hxfuxyy/ios-macan/tree/bf6106be492670acd05fac0ee7b7d037a48eafd9) |  |
| `work/root-src/IOStorageFamily` | [1b96f8f04b9d](https://github.com/apple-oss-distributions/IOStorageFamily/tree/1b96f8f04b9dff4dc0277ac43625bf694e62c5aa) | refer:IOStorageFamily pinned by port-full74/inputs.json |
| `work/uefi-dev/edk2-toolsrc` | [6951dfe7d59d](https://github.com/tianocore/edk2/tree/6951dfe7d59d144a3a980bd7eda699db2d8554ac) |  |
| `work/xnu-build/source/ArmCpu` | [5f3702697ed8](https://github.com/UniXNU/ArmCpu/tree/5f3702697ed80fd2e98594de1af7e32b4b77b08b) | driver:ArmCpu pinned by port-full74/inputs.json |
| `work/xnu-build/source/ArmDTPlatform` | [e8bd8d5de395](https://github.com/UniXNU/ArmDTPlatform/tree/e8bd8d5de395c6cbc00d762c1bef57dbd15a448d) | driver:ArmDTPlatform pinned by port-full74/inputs.json |
| `work/xnu-build/source/AvailabilityVersions` | [80d3cf03b6e9](https://github.com/apple-oss-distributions/AvailabilityVersions/tree/80d3cf03b6e9a9eebe90be15bea964dfa10c476e) | refer:AvailabilityVersions pinned by port-full74/inputs.json |
| `work/xnu-build/source/GopFramebuffer` | [96c183498769](https://github.com/UniXNU/GopFramebuffer/tree/96c183498769aadd9af774ee71588570afb9b5e3) | driver:GopFramebuffer pinned by port-full74/inputs.json |
| `work/xnu-build/source/IOHIDFamily` | [b454d0f15744](https://github.com/apple-oss-distributions/IOHIDFamily/tree/b454d0f15744b4aa28f5f4edbd51b18bb2e4aa21) | refer:IOHIDFamily pinned by port-full74/inputs.json |
| `work/xnu-build/source/QcomGeniSpi` | [eac47baefe6a](https://github.com/UniXNU/QcomGeniSpi/tree/eac47baefe6a5d2368a70351e6ad1b6361bedbe2) | driver:QcomGeniSpi pinned by port-full74/inputs.json |
| `work/xnu-build/source/corecrypto-2023` | [11fba65b12d8](https://github.com/ONLYA/corecrypto-2023/tree/11fba65b12d8830630e248dfa8344caf8b065f26) | refer:corecrypto-2023 pinned by port-full74/inputs.json |
| `work/xnu-build/source/iig-port` | [ea6d147d668c](https://github.com/Nyktis/iig-port/tree/ea6d147d668ca15d490da638012243fcd705f30d) |  |
| `work/xnu-build/source/libdispatch` | [934ff27e48ab](https://github.com/apple-oss-distributions/libdispatch/tree/934ff27e48ab7a6ee799442c5f19ebbb990567e8) | refer:libdispatch pinned by port-full74/inputs.json |
| `work/xnu-build/source/libplatform` | [8b02fc711d41](https://github.com/apple-oss-distributions/libplatform/tree/8b02fc711d41a40477bfe857dd39755f250d1d7e) | refer:libplatform pinned by port-full74/inputs.json |
| `work/xnu-build/source/libpthread` | [1ebf56b3a702](https://github.com/apple-oss-distributions/libpthread/tree/1ebf56b3a702df53213c2996e5e128a535d2577e) | refer:libpthread pinned by port-full74/inputs.json |
| `work/xnu-build/source/llvm` | [cd708029e0b2](https://github.com/llvm/llvm-project/tree/cd708029e0b2869e80abe31ddb175f7c35361f90) |  |
| `work/xnu-build/source/security-oss` | [69137e520532](https://github.com/apple-oss-distributions/Security/tree/69137e520532e175818418ad240a16f56684e8ad) |  |
| `work/xnu-build/source/trust` | [aca3beaa3dfb](https://github.com/apple-oss-distributions/xnu/tree/aca3beaa3dfbd42498b42c5e5ce20a938e6554e5) | Referenced directly by tracked build script. |
| `work/turnip/mesa` | [85fda3b36405](https://gitlab.freedesktop.org/mesa/mesa/tree/85fda3b36405bcaea8bffc64aa4f2651dc90770d) | Requires the 36 ordered patches in the pinned UniXNU adreno-compiler-inputs.json. |
| `work/turnip/metal2vulkan` | [87a869f7fc4b](https://github.com/UniXNU/metal2vulkan/tree/87a869f7fc4b73265d4812c40d8cccb6a83c7b17) | Clean base for the staged Metal bridge. |
| `work/turnip/Adreno740` | [18384cb4f5ed](https://github.com/UniXNU/Adreno740/tree/18384cb4f5ed73538c05c16ee5e66b8015f39028) | Turnip user ABI. Distinct from work/board/pinned/Adreno740. |
| `work/turnip/AdrenoPM4` | [282606b528b2](https://github.com/UniXNU/AdrenoPM4/tree/282606b528b2595bc4274ea7490b62b323f35a5f) | PM4 helpers compiled into the R57 Metal bundle. |
