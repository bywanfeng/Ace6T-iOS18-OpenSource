/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <mach/vm_param.h>
#include <vm/vm_kern_xnu.h>
#include <vm/vm_map_xnu.h>
#include <arm/pmap.h>
#include <arm/pmap/pmap_data.h>
#include "PlrCarveCheck.h"
#include "PlrCarveout.h"

_Static_assert(sizeof(pmap_io_range_t)==PLR_CARVE_ROW,"XNU range layout");
_Static_assert((PMAP_IO_RANGE_CARVEOUT|VM_WIMG_COPYBACK)==PLR_CARVE_WIMG,"22G100 carveout WIMG");

/* The pmap bootstrap builds an immutable sorted array from /defaults.
 * Match each independently held object to exactly one whole, typed record.
 * This API never creates a mapping and never confers ownership. */
int PlrCheckVolumeCarveout(uint64_t pa,uint64_t bytes,unsigned writable){
    if(PAGE_SHIFT!=12 || pa<0x8c0000000ULL || pa>=0xbe0000000ULL || writable>1 ||
       !bytes || bytes>(256ULL<<20) || bytes>0xbe0000000ULL-pa ||
       ((pa|bytes)&(PLR_FW_GRANULE-1)))return 0;
    const uint64_t last=pa+bytes-4096;
    const pmap_io_range_t *r=pmap_find_io_attr(pa);
    if(!r || r->addr!=pa || r->len!=bytes || r->wimg!=PLR_CARVE_WIMG ||
       r->signature!=(writable?PLR_CARVE_RW:PLR_CARVE_RO) || pmap_find_io_attr(last)!=r)return 0;
    const ppnum_t firstPage=(ppnum_t)(pa>>12),lastPage=(ppnum_t)(last>>12);
    return !pmap_valid_page(firstPage) && !pmap_valid_page(lastPage) &&
        pmap_bootloader_page(firstPage) && pmap_bootloader_page(lastPage) &&
        pmap_cache_attributes(firstPage)==PLR_CARVE_WIMG &&
        pmap_cache_attributes(lastPage)==PLR_CARVE_WIMG;
}
