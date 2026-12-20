// SPDX-License-Identifier: BSD-2-Clause-Patent
// Private to DarwinBoot. No DSP, SCM or SMMU programming.
#pragma once
#include "PlrAudioLease.h"
_Static_assert(sizeof(PlrAudioLease)==64 && PLR_FW_COUNT==40 &&
               EFI_PAGE_SIZE==4096 && sizeof(EFI_MEMORY_DESCRIPTOR)==40 &&
               EFI_MEMORY_DESCRIPTOR_VERSION==1 && EfiReservedMemoryType==0 &&
               (EFI_MEMORY_RO|EFI_MEMORY_WP|EFI_MEMORY_RP|EFI_MEMORY_RUNTIME)==0x8000000000023000ULL &&
               EFI_MEMORY_WB==8 && OFFSET_OF(EFI_MEMORY_DESCRIPTOR,Type)==0 &&
               OFFSET_OF(EFI_MEMORY_DESCRIPTOR,PhysicalStart)==8 &&
               OFFSET_OF(EFI_MEMORY_DESCRIPTOR,NumberOfPages)==24 &&
               OFFSET_OF(EFI_MEMORY_DESCRIPTOR,Attribute)==32,"audio reservation ABI");

// Reinitialized by the one-shot boot entry before parsing the ADT. Invalid
// metadata disables the optional reservation, never the volume boot path.
static UINTN PlrAudioOffset;
static EFI_PHYSICAL_ADDRESS PlrAudioReserveDma(EFI_PHYSICAL_ADDRESS heap) {
    if (!PlrAudioOffset || PlrAudioOffset==MAX_UINTN || !plrAudioInPool(heap,PlrAudioPdBytes))
        return 0;
    EFI_PHYSICAL_ADDRESS pool = 0xc223ffffULL;
    if (gBS->AllocatePages(AllocateMaxAddress,EfiReservedMemoryType,
                           EFI_SIZE_TO_PAGES(PlrAudioPoolBytes),&pool)!=EFI_SUCCESS) return 0;
    if (!plrAudioInPool(pool,PlrAudioPoolBytes) ||
        (heap < pool+PlrAudioPoolBytes && pool < heap+PlrAudioPdBytes)) {
        gBS->FreePages(pool,EFI_SIZE_TO_PAGES(PlrAudioPoolBytes));
        return 0;
    }
    return pool;
}

static int PlrAudioIdentityMap(UINT64 at, UINT64 bytes) {
    UINT64 saved;
    __asm__ volatile("mrs %0, par_el1":"=r"(saved));
    int ok=1;
    for (UINT64 p=at; p<at+bytes; p+=4096) {
        UINT64 result;
        __asm__ volatile("at s1e1w, %1; isb; mrs %0, par_el1":"=r"(result):"r"(p):"memory");
        if ((result&1) || (result&0xfffffffff000ULL)!=p || (result>>56)!=0xff) {
            ok=0;
            break;
        }
    }
    __asm__ volatile("msr par_el1, %0; isb"::"r"(saved):"memory");
    return ok;
}

// Only called with the current attempt's raw coverage and closed producer.
// An unsuccessful EBS key is never copied to the live device tree.
static void PlrAudioSeal(PlrAudioLease *r, const PlrLifetime *life, UINT64 xnu, UINT64 xnuBytes,
                         const VOID *map, UINTN bytes, UINTN stride, UINT32 version) {
    r->flags=0;
    r->finalCount=plrAudioCoverage(r,map,bytes,stride,version);
    if (r->rawCount) r->flags |= PlrAudioRaw;
    if (r->finalCount && r->rawCount==r->finalCount) r->flags |= PlrAudioFinal;
    if (plrAudioDisjoint(r,xnu,xnuBytes,life->usbRx,life->usbTx,life->starts,life->sizes,PLR_FW_COUNT))
        r->flags |= PlrAudioClear;
    if (r->flags==(PlrAudioRaw|PlrAudioFinal|PlrAudioClear) &&
        PlrAudioIdentityMap(r->heap,r->heapBytes) && PlrAudioIdentityMap(r->pool,r->poolBytes)) {
        r->flags |= PlrAudioIdentity;
        // This pool has never been submitted. Clean the full allocation,
        // including alignment padding and the reserved table pages.
        ZeroMem((VOID *)(UINTN)r->pool,r->poolBytes);
        DarwinFlush(r->pool,r->poolBytes);
        r->flags |= PlrAudioClean;
    }
    r->crc=plrAudioCrc(r);
}
