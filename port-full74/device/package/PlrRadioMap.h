// SPDX-License-Identifier: BSD-2-Clause-Patent
// C11 only. Inspect descriptor fields in the existing EFI map. Never access,
// allocate or assign the described pages. A map is not an ownership grant.
#pragma once
#include <stdint.h>
#include <stddef.h>
#define PLR_RMAP_AT 0x770u
#define PLR_RMAP_TAG 0x313050414d524c50ULL /* PLRMAP01 */
enum { PlrRadioWindows=8, PlrRadioDescriptors=2048 };
typedef struct { uint32_t at, bytes; } PlrRadioSpan;
static const PlrRadioSpan plrRadioWindows[PlrRadioWindows]={
    {0x81d00000u,0x00200000u}, // SMEM
    {0x84a00000u,0x05100000u}, // DSM1
    {0x89b00000u,0x00e80000u}, // DSM2, disabled on C11
    {0x8aa00000u,0x0d800000u}, // MPSS
    {0x99500000u,0x00080000u}, // MPSS DTB
    {0x99580000u,0x00010000u}, // IPA firmware
    {0x99590000u,0x0000a000u}, // IPA GSI
    {0x9959a000u,0x00002000u}, // adjacent GPU microcode
};
enum {
    PlrRadioRuntime=1, PlrRadioWB=2, PlrRadioUC=4, PlrRadioWC=8,
    PlrRadioUnordered=16, PlrRadioGap=32, PlrRadioInvalid=64,
    PlrRadioOverlap=128, PlrRadioMedia=256, PlrRadioXnu=512,
    PlrRadioUsbHistory=1024, PlrRadioMask=2047
};
// Each fixed span is smaller than 65536 pages. Flagged rows are diagnostic
// only. In particular, a duplicate plus a hole cannot count as full coverage.
typedef struct { uint16_t seen, reserved, types, flags; } PlrRadioCoverage;
typedef struct {
    uint64_t tag;
    PlrRadioCoverage map[2][PlrRadioWindows];
    uint16_t count[2];
    uint32_t crc;
} PlrRadioMap;
// Bind to the two fields already present in the adjacent PlrLifetime record.
// The checksum detects stale/corrupt diagnostics, never authorizes access.
static inline uint32_t plrRadioCrc(const PlrRadioMap *m,uint64_t epoch,uint64_t key) {
    const uint8_t *p=(const uint8_t *)m;
    const uint64_t binding[2]={epoch,key};
    const size_t n=offsetof(PlrRadioMap,crc);
    uint32_t value=~0u;
    for (size_t i=0;i<n+sizeof(binding);i++) {
        value^=i<n?p[i]:((const uint8_t *)binding)[i-n];
        for (unsigned k=0;k<8;k++) value=(value>>1)^(0xedb88320u&(0u-(value&1u)));
    }
    return ~value;
}
static inline int plrRadioValid(const PlrRadioMap *m,uint64_t epoch,uint64_t key) {
    if (!m || !epoch || !key || m->tag!=PLR_RMAP_TAG ||
        m->crc!=plrRadioCrc(m,epoch,key)) return 0;
    for (unsigned s=0;s<2;s++) {
        if (m->count[s]>PlrRadioDescriptors) return 0;
        for (unsigned i=0;i<PlrRadioWindows;i++) {
            const PlrRadioCoverage *r=&m->map[s][i];
            if (r->reserved>r->seen || (r->flags&~PlrRadioMask) ||
                (!m->count[s] && !(r->flags&PlrRadioInvalid))) return 0;
        }
    }
    return 1;
}
static inline int plrRadioOverlaps(unsigned window,uint64_t at,uint64_t bytes) {
    if (window>=PlrRadioWindows || !bytes) return 0;
    const PlrRadioSpan region=plrRadioWindows[window];
    return at<(uint64_t)region.at+region.bytes && (at>=region.at || bytes>region.at-at);
}
static inline int plrRadioComplete(const PlrRadioCoverage *r,unsigned index) {
    return r && index<PlrRadioWindows && r->seen==plrRadioWindows[index].bytes/4096 &&
        r->seen==r->reserved && r->types==1 &&
        !(r->flags&~(PlrRadioWB|PlrRadioUC|PlrRadioWC));
}
static inline void plrRadioStart(PlrRadioMap *report) {
    report->tag=PLR_RMAP_TAG;
    report->crc=0;
    for (unsigned s=0;s<2;s++) {
        report->count[s]=0;
        for (unsigned i=0;i<PlrRadioWindows;i++) {
            PlrRadioCoverage *r=&report->map[s][i];
            r->seen=r->reserved=r->types=0;
            r->flags=PlrRadioInvalid;
        }
    }
}
// Input is the EFI descriptor byte buffer, never a pointer from one of its
// descriptors. Compare both views from the same GetMemoryMap key. Reads are
// unaligned-safe. The call site verifies the descriptor ABI at build time.
static inline void plrRadioScan(PlrRadioMap *report,unsigned side,const void *map,
                                size_t bytes,size_t stride,uint32_t version) {
    if (!report || side>=2) return;
    uint32_t next[PlrRadioWindows];
    PlrRadioCoverage *rows=report->map[side];
    report->count[side]=0;
    for (unsigned i=0;i<PlrRadioWindows;i++) {
        rows[i].seen=rows[i].reserved=rows[i].types=rows[i].flags=0;
        next[i]=plrRadioWindows[i].at;
    }
    int bad=!map || !bytes || stride<40 || stride>4096 || bytes%stride ||
            bytes/stride>PlrRadioDescriptors || version!=1 || (uintptr_t)map>UINTPTR_MAX-bytes;
    if (!bad) for (size_t k=0;k<bytes;k+=stride) {
        const uint8_t *d=(const uint8_t *)map+k;
        uint32_t type;
        uint64_t at,pages,attrs;
        __builtin_memcpy(&type,d,4);
        __builtin_memcpy(&at,d+8,8);
        __builtin_memcpy(&pages,d+24,8);
        __builtin_memcpy(&attrs,d+32,8);
        if (!pages || (at&4095) || pages>((~(uint64_t)0-at)/4096)) { bad=1; break; }
        const uint64_t end=at+pages*4096;
        for (unsigned i=0;i<PlrRadioWindows;i++) {
            const uint32_t lo=plrRadioWindows[i].at, hi=lo+plrRadioWindows[i].bytes;
            if (at>=hi || end<=lo) continue;
            PlrRadioCoverage *r=&rows[i];
            const uint32_t a=at>lo?(uint32_t)at:lo, b=end<hi?(uint32_t)end:hi;
            const uint32_t span=(b-a)/4096;
            // Out-of-order and overlapping ranges are ambiguous. Refuse to
            // infer coverage by summing them, even when totals happen to fit.
            if (a<next[i]) r->flags|=PlrRadioUnordered;
            if (a>next[i]) r->flags|=PlrRadioGap;
            if (b>next[i]) next[i]=b;
            if (r->seen+span>plrRadioWindows[i].bytes/4096) r->flags|=PlrRadioOverlap;
            else {
                r->seen=(uint16_t)(r->seen+span);
                if (!type && !(attrs>>63)) r->reserved=(uint16_t)(r->reserved+span);
            }
            r->types|=(uint16_t)(1u<<(type<15?type:15));
            if (attrs>>63) r->flags|=PlrRadioRuntime;
            if (attrs&8) r->flags|=PlrRadioWB;
            if (attrs&1) r->flags|=PlrRadioUC;
            if (attrs&2) r->flags|=PlrRadioWC;
        }
    }
    if (!bad) report->count[side]=(uint16_t)(bytes/stride);
    for (unsigned i=0;i<PlrRadioWindows;i++) {
        if (bad) rows[i].flags|=PlrRadioInvalid;
        if (next[i]!=plrRadioWindows[i].at+plrRadioWindows[i].bytes) rows[i].flags|=PlrRadioGap;
    }
}
