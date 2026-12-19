/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Only for fully validated, owner-held, currently unmapped, ordinary WB RAM. */
uint8_t *PlrMapVolumePages(uint64_t pa,uint64_t bytes,int writable);
void PlrUnmapVolumePages(uint8_t *address,uint64_t bytes);
#ifdef __cplusplus
}
#endif
