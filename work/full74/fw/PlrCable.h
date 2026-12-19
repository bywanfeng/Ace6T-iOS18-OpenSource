/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#pragma once
#include <Uefi.h>
#define PLR_CABLE_MAX (1024u * 1024u)
#define PLR_CABLE_VID 0x1209u
#define PLR_CABLE_PID 0x0001u
#ifdef __cplusplus
extern "C" {
#endif
/* Single use per image, serialized at TPL_APPLICATION. No automatic fallback.
 * On any failure abandon this boot. The adapter never lends caller memory to DMA.
 * Close before the final memory map. A failed Close does NOT prove quiescence. */
void *PlrCableOpen(EFI_BOOT_SERVICES *);
int PlrCableSend(void *,const void *,UINTN);
int PlrCableReceive(void *,void *,UINTN);
int PlrCableClose(void *);
#ifdef __cplusplus
}
#endif

int PlrCableBuffers(void *,UINT64 *,UINT64 *);
