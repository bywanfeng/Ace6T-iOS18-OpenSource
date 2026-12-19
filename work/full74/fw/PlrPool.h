/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#pragma once
#include "PlrReserve.h"

/* Selection filter for PlrBootPrepare. It only removes availability, never
 * introduces memory to EFI. PLR110's dedicated direct-boot allocator admits
 * ranges in [0x8c0000000,0xbe0000000). All higher-priority exclusions stay
 * in the original map. The existing AllocatePages and final PlrSeal checks
 * remain mandatory. Do not feed this projection to ExitBootServices. */
static inline int PlrPoolContains(uint64_t a, uint64_t n) {
    return a >= 0x8c0000000ULL && a < 0xbe0000000ULL && n && n <= 0xbe0000000ULL - a;
}
// XNU's chosen/dram-base and dram-size describe only the first bank.
// The independent volume buffers may use either eligible EFI range.
static inline int PlrXnuBankContains(uint64_t a, uint64_t n) {
    return PlrPoolContains(a,n) && a<0xa00000000ULL && n<=0xa00000000ULL-a;
}
static inline int PlrPoolLimit(PlrDescriptor *m, size_t n, PlrSpan xnu) {
    if (!m || !n || n > 2048 || xnu.size != PLR_FW_XNU ||
        !PlrXnuBankContains(xnu.at,xnu.size)) return 0;
    for (size_t i = 0; i < n; ++i) {
        if (m[i].type == 7 && !PlrPoolContains(m[i].start,m[i].length))
            m[i].type = 0;
    }
    return 1;
}
static inline int PlrPoolCheck(const PlrAllocation *a) {
    if (!a || a->pending != ((1ULL<<PLR_FW_COUNT)-1) || a->plan.count != PLR_FW_COUNT ||
        a->plan.xnuBytes != PLR_FW_XNU ||
        !PlrXnuBankContains(a->plan.xnuBase,a->plan.xnuBytes)) return 0;
    for (unsigned i=0; i < PLR_FW_COUNT; ++i) {
        const PLR_FW_RANGE *r=&a->plan.ranges[i];
        if (!PlrPoolContains(r->at,r->bytes)) return 0;
    }
    return 1;
}
