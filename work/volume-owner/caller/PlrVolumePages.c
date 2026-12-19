/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <mach/vm_param.h>
#include <vm/vm_kern_xnu.h>
#include <vm/vm_map_xnu.h>
#include <arm/pmap.h>
#include <machine/machine_routines.h>
#include <arm64/proc_reg.h>
#include "PlrVolumePages.h"
#include "PlrVolumeMap.h"
#include "PlrWire.h"
#include "PlrCarveCheck.h"

/* Mirrors the unmappable, post-VM allocation path of arm/io_map.c.
 * Use the dedicated PLR submap, 16 KiB VA alignment, failable allocations and
 * per-page wired insertion. pmap_map_block would panic on insertion failure. */
uint8_t *PlrMapVolumePages(uint64_t pa,uint64_t bytes,int writable){
    if(PAGE_SHIFT!=12 || pa<0x8c0000000ULL || pa>=0xbe0000000ULL ||
       !bytes || bytes>(256ULL<<20) || bytes>0xbe0000000ULL-pa ||
       ((pa|bytes)&(PLR_FW_GRANULE-1)) || (writable!=0 && writable!=1))return NULL;
    if(!PlrCheckVolumeCarveout(pa,bytes,(unsigned)writable))return NULL;
    for(uint64_t off=0;off<bytes;off+=4096){
        if(pmap_valid_page((ppnum_t)((pa+off)>>12)))return NULL;
    }
    vm_map_t map=PlrVolumeMapGet();
    if(!map || map==kernel_map)return NULL;
    vm_offset_t start=0;
    if(kernel_memory_allocate(map,&start,bytes,PLR_FW_GRANULE-1,
                              KMA_PAGEABLE|KMA_DATA,VM_KERN_MEMORY_IOKIT)!=KERN_SUCCESS)return NULL;
    if(start<VM_MIN_KERNEL_ADDRESS || start>VM_MAX_KERNEL_ADDRESS-(bytes-1) ||
       (start&(PLR_FW_GRANULE-1))){
        kmem_free(map,start,bytes);
        return NULL;
    }
    const vm_prot_t prot=writable ? VM_PROT_READ|VM_PROT_WRITE : VM_PROT_READ;
    const uint64_t expected=ARM_PTE_NX|ARM_PTE_PNX|
        ARM_PTE_AP((uint64_t)(writable?AP_RWNA:AP_RONA));
    uint64_t inserted=0;
    while(inserted<bytes){
        vm_offset_t va=start+inserted;
        uint64_t phys=pa+inserted;
        if(ml_vtophys(va) || pmap_enter_options_addr(kernel_pmap,va,phys,prot,VM_PROT_NONE,
            VM_WIMG_COPYBACK,TRUE,0,NULL,PMAP_MAPPING_TYPE_INFER)!=KERN_SUCCESS)goto fail;
        inserted+=4096;
        if(ml_vtophys(va)!=phys || pmap_get_arm64_prot(kernel_pmap,va)!=expected)goto fail;
    }
    return (uint8_t *)start;
fail:
    if(inserted)pmap_remove(kernel_pmap,start,start+inserted);
    kmem_free(map,start,bytes);
    return NULL;
}
void PlrUnmapVolumePages(uint8_t *address,uint64_t bytes){
    vm_map_t map=PlrVolumeMapGet();
    vm_offset_t start=(vm_offset_t)address;
    pmap_remove(kernel_pmap,start,start+bytes);
    kmem_free(map,start,bytes);
}
