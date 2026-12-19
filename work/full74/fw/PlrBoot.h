/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#pragma once
#include <Uefi.h>
#include "PlrStream.h"
#include "PlrLifetime.h"
PlrPageOps PlrEfiOps(EFI_BOOT_SERVICES *);
size_t PlrEfiMap(const void *,size_t,size_t,UINT32,PlrDescriptor *,size_t);
typedef struct {
    PlrLifetime life;
    PlrJournal journal;
    PlrAllocation allocation;
    PlrTransfer transfer;
    // A failed stop keeps the transfer and the reserved pages pinned until reset.
    unsigned producerActive,producerClosed;
    PlrDescriptor descriptors[2048];
    PlrSpec spec[PLR_FW_COUNT];
    uint8_t *tree;
    size_t bytes;
    uint8_t *record;
    uint8_t last[PLR_FW_BYTES];
    uint8_t *carve;
    uint8_t lastCarve[PLR_CARVE_BYTES];
} PlrBoot;
int PlrBootPrepare(PlrBoot *,EFI_BOOT_SERVICES *,PlrSpan,PlrSpan,UINT64,
                   const PlrSpec *,PlrStreamOps,uint8_t *,size_t);
int PlrBootFinish(PlrBoot *,const void *,size_t,size_t,UINT32);
int PlrBootDrop(PlrBoot *,EFI_BOOT_SERVICES *);
