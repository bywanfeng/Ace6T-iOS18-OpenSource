# R59 PLR110 的 IPA 与 GSI 静态证据

在仓库根目录执行 `work/venv/bin/python -B tools/plr_ipa.py` 和 `work/venv/bin/python -B tools/tests/r59/test-ipa.py`。工具复用 R58 的只读 C11 OTA 解析器、protobuf 与 fdtget。已在本机提取成功，六项合成测试通过。只输出表项，没有写出固件或读取实际设备。

已归档的 live.dtb 给出 qcom,ipa-hw-ver 为 0x18、EE 为 0、模式为 0、配置偏移 0x140000。对照 [一加 SM8845 的版本枚举](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/oneplus/sm8845_b_16.0.0_ace_6t/vendor/qcom/opensource/dataipa/drivers/platform/msm/include/uapi/linux/msm_ipa.h#L1004)，24 对应 IPA 5.5。设备树只证明配置，没有读取硬件版本寄存器。

从通过固定摘要检查的 C11 vendor_dlkm 的 ext4 稀疏区段还原 lib/modules/ipam.ko，长度 6349984 字节，SHA-256 为 `a0dbeda9e1d46674916ca81ca7d86bef855616d334e0ffa0d10864607fe66d55`。沿 ELF64 的 .rela.data 中 ABS64 重定位恢复 ipa_clients_strings 客户端名称。ipa3_ep_mapping 有 24 行，每行 134 项，每项 52 字节。[官方映射表](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/oneplus/sm8845_b_16.0.0_ace_6t/vendor/qcom/opensource/dataipa/drivers/platform/msm/ipa/ipa_v3/ipa_utils.c#L5532-L5651) 的普通上行、普通下行、聚合下行三组七字段同时匹配的唯一行号为 23，从零起算。[字段定义](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/oneplus/sm8845_b_16.0.0_ace_6t/vendor/qcom/opensource/dataipa/drivers/platform/msm/include/linux/ipa.h#L1225-L1242) 区分管道和通道。

| APPS_WAN 后缀 | 客户端索引 | IPA 管道 | GSI 通道 | IF TLV | IF AOS |
| --- | --- | --- | --- | --- | --- |
| PROD | 34 | 2 | 11 | 25 | 32 |
| CONS | 35 | 24 | 1 | 9 | 9 |
| COAL_CONS | 95 | 23 | 4 | 8 | 23 |
| LOW_LAT_PROD | 104 | 4 | 9 | 8 | 16 |
| LOW_LAT_CONS | 105 | 32 | 8 | 9 | 9 |
| LOW_LAT_DATA_PROD | 120 | 10 | 5 | 10 | 16 |
| LOW_LAT_DATA_CONS | 121 | 33 | 10 | 9 | 9 |

[一加 rmnet_ipa.c](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/oneplus/sm8845_b_16.0.0_ace_6t/vendor/qcom/opensource/dataipa/drivers/platform/msm/ipa/ipa_v3/rmnet_ipa.c#L2333-L2505) 定义普通 EPID 1、低延迟 EPID 5。GET_EP_PAIR 从对端视角取 producer 24 和 consumer 2。[libqmi 类型](https://github.com/linux-mobile-broadband/libqmi/blob/main/src/libqmi-glib/qmi-enums.h#L193) 中 Embedded 为 4。[WDA Get Data Format](https://github.com/linux-mobile-broadband/libqmi/blob/main/data/qmi-service-wda.json#L169-L187) 消息 0x21 的可选 TLV 0x10 包含类型和接口 ID。普通接口 (4,1) 只是公开驱动与协议的交集，未从 OTA 证明 WDA 在运行时接受该参数。服务发现、实例、QMAP 和聚合协商、事件环、SMMU、复位与收发均未实测。
