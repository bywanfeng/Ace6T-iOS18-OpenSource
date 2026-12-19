/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#pragma once
#include "PlrBoot.h"
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/BlockIo.h>
typedef struct {
    EFI_BOOT_SERVICES *bs;
    EFI_FILE_PROTOCOL *root,*file;
    EFI_BLOCK_IO_PROTOCOL *disk;
    UINT32 mediaID,slot;
    UINT64 next;
    PlrBoot *boot;
    VOID *bounce;
    UINTN bounceBytes;
    void *cable;
    uint64_t usbBytes;
    uint32_t usbBlocks;
} PlrMedia;
int PlrReadSegment(void *,uint32_t,uint64_t,uint8_t *,size_t);
int PlrCloseMedia(PlrMedia *);
int PlrDigest(const void *,size_t,uint8_t *);
int PlrGetInput(PlrMedia *,PlrBoot *,EFI_BOOT_SERVICES *,PlrStreamOps *,const PlrSpec **);
