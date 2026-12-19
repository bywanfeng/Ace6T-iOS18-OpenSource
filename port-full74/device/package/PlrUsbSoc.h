/* SPDX-License-Identifier: MIT
 * QcomXnuUsbDebug, adapted from soc/Sm8550.h. PLR110 C.11, inherited HS PHY.
 * device/live.dts:884,8262,8360,25038-25130, XBL GCC_CLK_CTL_REG and
 * work/mu-panel/spi4/source/drivers/clk/qcom/gcc-alor.c (USB30_PRIM).
 * Offsets are from GCC 0x100000, NOT ClockDxe's 0x110000 base.
 */
#ifndef QUD_PLR110_H
#define QUD_PLR110_H
#define QUD_SOC_NAME "plr110-inherited"
#define QUD_USB_VID 0x1209u
#define QUD_USB_PID 0x316du
#define QUD_USB_SERIAL "PLR110XNU"
#define QUD_USB_PRODUCT "PLR110 XNU Log"
#define QUD_GCC_BASE 0x00100000ULL
#define QUD_GCC_BYTES 0x40000u
#define QUD_DWC3_BASE 0x0a600000ULL
#define QUD_DWC3_BYTES 0x100000u
#define QUD_SMMU_BASE 0x15000000ULL
#define QUD_SMMU_BYTES 0x100000ULL
#define QUD_STREAM_ID 0x40u
#define QUD_DMA_IOVA 0x90000000ULL
#define QUD_GCC_CBCR_OFFSETS {0x39018u,0x39090u,0x39094u,0x3902cu,0x39028u}
#define QUD_GCC_BCR_OFFSET 0x39000u
#define QUD_GCC_GDSCR_OFFSET 0x39004u
#define QUD_GCC_CFG_GDSCR_OFFSET 0x39008u
#define QUD_QSCRATCH_HS_PHY_CTRL_OFFSET 0xf8810u
#define QUD_QSCRATCH_VBUS_MASK ((1u<<20)|(1u<<28))
#define QUD_PSCI_SMC_RESET 0
#endif
