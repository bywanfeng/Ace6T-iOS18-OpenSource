/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#pragma once
#include "PlrWire.h"

/* XNU 11417.140.69 osfmk/arm/pmap/pmap_data.h pmap_io_range_t.
 * The table records the VM classification of existing EFI allocations.
 * It does not authorize physical access. No monitor or ownership flags. */
#define PLR_CARVE_PROPERTY "pmap-io-ranges"
#define PLR_CARVE_ROW 24u
#define PLR_CARVE_BYTES (PLR_FW_COUNT * PLR_CARVE_ROW)
#define PLR_CARVE_WIMG 0x40000002u /* PMAP_IO_RANGE_CARVEOUT | VM_WIMG_COPYBACK */
#define PLR_CARVE_RO 0x504c5249u   /* PLRI */
#define PLR_CARVE_RW 0x504c5257u   /* PLRW */

/* Call only after PlrSeal has accepted the final, complete EFI memory map.
 * Validate the exact allocation window again before populating the ADT.
 * PlrFwWrite handles ADT property values with only four-byte alignment. */
static inline int PlrEncodeCarveouts(uint8_t *out,size_t n,const PLR_FW_LAYOUT *layout) {
    if (!out || n!=PLR_CARVE_BYTES || !layout || !layout->epoch ||
        layout->count!=PLR_FW_COUNT || layout->xnuBytes!=PLR_FW_XNU ||
        !layout->xnuBase || (layout->xnuBase&(PLR_FW_GRANULE-1)) ||
        layout->xnuBase>UINT64_MAX-layout->xnuBytes) return 0;
    for(size_t k=0;k<n;k++)if(out[k])return 0;
    for(unsigned i=0;i<PLR_FW_COUNT;i++){
        const PLR_FW_RANGE *r=&layout->ranges[i];
        if(r->slot!=i || r->use!=(i<PLR_FW_IMAGES?1u:2u) || !r->at ||
           !r->bytes || r->bytes>(256ULL<<20) || r->at>UINT64_MAX-r->bytes ||
           ((r->at|r->bytes)&(PLR_FW_GRANULE-1)) ||
           (r->at<layout->xnuBase+layout->xnuBytes && layout->xnuBase<r->at+r->bytes))return 0;
        for(unsigned j=0;j<i;j++){
            const PLR_FW_RANGE *q=&layout->ranges[j];
            if(q->at<r->at+r->bytes && r->at<q->at+q->bytes)return 0;
        }
    }
    for(unsigned i=0;i<PLR_FW_COUNT;i++){
        const PLR_FW_RANGE *r=&layout->ranges[i];
        uint8_t *p=out+PLR_CARVE_ROW*i;
        PlrFwWrite(p,8,r->at);
        PlrFwWrite(p+8,8,r->bytes);
        PlrFwWrite(p+16,4,PLR_CARVE_WIMG);
        PlrFwWrite(p+20,4,i<PLR_FW_IMAGES?PLR_CARVE_RO:PLR_CARVE_RW);
    }
    return 1;
}
