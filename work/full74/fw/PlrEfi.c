/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Uefi.h>
#include "PlrReserve.h"
_Static_assert(EfiConventionalMemory==7 && EfiLoaderCode==1 && EfiLoaderData==2,"Unexpected EFI type");
_Static_assert(EFI_PAGE_SIZE==4096,"Unexpected EFI page");
static int acquire(void *ctx,uint64_t addr,uint64_t length){
    EFI_BOOT_SERVICES *bs=(EFI_BOOT_SERVICES *)ctx;
    EFI_PHYSICAL_ADDRESS base=addr;
    EFI_STATUS rc=bs->AllocatePages(AllocateAddress,EfiLoaderData,length>>12,&base);
    if(EFI_ERROR(rc))return 0;
    if(base!=addr){bs->FreePages(base,length>>12);return 0;}
    return 1;
}
static int release(void *ctx,uint64_t addr,uint64_t length){
    EFI_BOOT_SERVICES *bs=(EFI_BOOT_SERVICES *)ctx;
    return !EFI_ERROR(bs->FreePages(addr,length>>12));
}
PlrPageOps PlrEfiOps(EFI_BOOT_SERVICES *bs){
    if(!bs || !bs->AllocatePages || !bs->FreePages)return (PlrPageOps){0};
    return (PlrPageOps){bs,acquire,release};
}
/* Use the stride actually returned by EFI. Do not reinterpret protected or
 * runtime pages as available DRAM, even with a conventional memory type. */
size_t PlrEfiMap(const void *src,size_t bytes,size_t stride,UINT32 version,PlrDescriptor *dst,size_t capacity){
    if(!src || !dst || ((UINTN)src&7) || (stride&7) || stride<sizeof(EFI_MEMORY_DESCRIPTOR) ||
       version!=EFI_MEMORY_DESCRIPTOR_VERSION || !bytes || bytes%stride || bytes/stride>capacity ||
       bytes/stride>2048 || (UINTN)src>MAX_UINTN-bytes)return 0;
    for(size_t k=0;k<bytes/stride;k++){
        const EFI_MEMORY_DESCRIPTOR *e=(const EFI_MEMORY_DESCRIPTOR *)((const UINT8 *)src+k*stride);
        if(!e->NumberOfPages || e->NumberOfPages>(MAX_UINT64>>12))return 0;
        uint32_t t=e->Type;
        if((e->Attribute&(EFI_MEMORY_RUNTIME|EFI_MEMORY_RO|EFI_MEMORY_WP|EFI_MEMORY_RP)) ||
           !(e->Attribute&EFI_MEMORY_WB))t=EfiReservedMemoryType;
        dst[k]=(PlrDescriptor){e->PhysicalStart,e->NumberOfPages<<12,t};
    }
    return bytes/stride;
}
