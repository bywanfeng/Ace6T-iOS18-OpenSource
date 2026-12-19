/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>
/* C.11 qupv3_1_geni_se@ac0000. Two payload pages only. */
#define PLR_SPI_IOVA 0x40000000ULL
#define PLR_SPI_PT 12288u
#define PLR_SPI_BYTES 8192u
#ifdef __cplusplus
extern "C" {
#endif
int plr_spi_domain(volatile uint32_t *engine, void *arena, uint64_t pa, unsigned *stage);
int plr_spi_domain_live(void);
#ifdef __cplusplus
}
#endif
