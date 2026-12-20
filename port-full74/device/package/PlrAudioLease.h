// SPDX-License-Identifier: BSD-2-Clause-Patent
// C.11 low DXE pool. Reserved pages are pinned for this boot. Neither a
// firmware receipt nor the absence of an XNU mapping authorizes DSP DMA.
#pragma once
#include <stdint.h>
#include <stddef.h>
#define PLR_AUDIO_PROPERTY "plr-audio-reservation"
#define PLR_AUDIO_TAG 0x3130445541524c50ULL
enum {
    PlrAudioPdBytes = 3u << 20,
    // 195 FastRPC + 3 table pages, rounded to a 16 KiB boundary, then
    // 3 PCM + 3 table pages. The extra 3 pages cover initial alignment.
    PlrAudioRpcBytes = 198u << 12, PlrAudioPcmOffset = 200u << 12,
    PlrAudioPcmBytes = 6u << 12, PlrAudioPoolBytes = 211u << 12,
    PlrAudioRaw = 1, PlrAudioFinal = 2, PlrAudioIdentity = 4,
    PlrAudioClear = 8, PlrAudioClean = 16, PlrAudioAll = 31
};
typedef struct {
    uint64_t tag, epoch, key, heap, pool;
    uint32_t heapBytes, poolBytes, rawCount, finalCount, flags, crc;
} PlrAudioLease;
static inline uint32_t plrAudioCrc(const PlrAudioLease *r) {
    uint32_t v = ~0u;
    const uint8_t *p = (const uint8_t *)r;
    for (size_t i = 0; i < offsetof(PlrAudioLease, crc); ++i) {
        v ^= p[i];
        for (unsigned j = 0; j < 8; ++j) v = (v >> 1) ^ (0xedb88320u & (0u - (v & 1)));
    }
    return ~v;
}
static inline int plrAudioInPool(uint64_t at, uint64_t bytes) {
    return at >= 0xbbd40000ULL && at < 0xc2240000ULL && bytes &&
           !((at | bytes) & 4095) && bytes <= 0xc2240000ULL - at;
}
static inline uint64_t plrAudioRpcBase(const PlrAudioLease *r) {
    return (r->pool + 16383) & ~16383ULL;
}
static inline int plrAudioLayout(const PlrAudioLease *r) {
    if (r->heapBytes != PlrAudioPdBytes || r->poolBytes != PlrAudioPoolBytes ||
        !plrAudioInPool(r->heap,r->heapBytes) || !plrAudioInPool(r->pool,r->poolBytes) ||
        (r->heap < r->pool+r->poolBytes && r->pool < r->heap+r->heapBytes)) return 0;
    return plrAudioRpcBase(r)+PlrAudioPcmOffset+PlrAudioPcmBytes <= r->pool+r->poolBytes;
}
static inline int plrAudioSeparate(const PlrAudioLease *r, uint64_t at, uint64_t bytes) {
    if (!at || !bytes || at > UINT64_MAX - bytes) return 0;
    return (at >= r->heap+r->heapBytes || at+bytes <= r->heap) &&
           (at >= r->pool+r->poolBytes || at+bytes <= r->pool);
}
static inline int plrAudioDisjoint(const PlrAudioLease *r, uint64_t xnu, uint64_t xnuBytes,
                                   uint64_t rx, uint64_t tx, const uint64_t *starts,
                                   const uint64_t *sizes, unsigned count) {
    if (!plrAudioLayout(r) || !starts || !sizes || count != 40 ||
        !plrAudioSeparate(r,xnu,xnuBytes) || !plrAudioSeparate(r,rx,1048576) ||
        !plrAudioSeparate(r,tx,1048576) || !plrAudioSeparate(r,0xfc800000ULL,0x02b00000)) return 0;
    for (unsigned i = 0; i < count; ++i)
        if (!plrAudioSeparate(r,starts[i],sizes[i])) return 0;
    return 1;
}
// Check the EFI byte stream, not PlrEfiMap's projection (which deliberately
// converts other protected/non-WB memory into type 0). Adjacent descriptors
// may cover the allocation. A hole or duplicate page invalidates the range.
static inline uint32_t plrAudioCoverage(const PlrAudioLease *r, const void *map,
                                        size_t bytes, size_t stride, uint32_t version) {
    if (!map || version != 1 || !bytes || stride < 40 || stride > 4096 ||
        (stride & 7) || bytes % stride || bytes / stride > 2048 ||
        (uintptr_t)map > UINTPTR_MAX - bytes || !plrAudioLayout(r)) return 0;
    const uint64_t lo[] = {r->heap,r->pool};
    const uint64_t hi[] = {r->heap+r->heapBytes,r->pool+r->poolBytes};
    uint64_t next[] = {lo[0],lo[1]};
    for (size_t i = 0; i < bytes; i += stride) {
        const uint8_t *p = (const uint8_t *)map + i;
        uint32_t type;
        uint64_t at, pages, attr;
        __builtin_memcpy(&type,p,4);
        __builtin_memcpy(&at,p+8,8);
        __builtin_memcpy(&pages,p+24,8);
        __builtin_memcpy(&attr,p+32,8);
        if (!pages || (at & 4095) || pages > (UINT64_MAX-at)/4096) return 0;
        const uint64_t end = at + pages*4096;
        for (unsigned n = 0; n < 2; ++n) {
            if (at >= hi[n] || end <= lo[n]) continue;
            if (type || !(attr & 8) || (attr & 0x8000000000023000ULL) ||
                (at < lo[n] ? lo[n] : at) != next[n]) return 0;
            next[n] = end > hi[n] ? hi[n] : end;
        }
    }
    return next[0]==hi[0] && next[1]==hi[1] ? (uint32_t)(bytes/stride) : 0;
}
static inline int plrAudioBound(const PlrAudioLease *r, uint64_t epoch, uint64_t key,
                                const void *pair, unsigned bytes) {
    if (!r || !epoch || !key || !pair || bytes != 16 || r->tag != PLR_AUDIO_TAG ||
        r->epoch != epoch || r->key != key || r->flags != PlrAudioAll || !r->rawCount ||
        r->rawCount > 2048 || r->rawCount != r->finalCount || r->crc != plrAudioCrc(r) ||
        !plrAudioLayout(r)) return 0;
    uint64_t p[2];
    __builtin_memcpy(p,pair,sizeof(p));
    return p[0] == r->heap && p[1] == r->heapBytes;
}
