/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "PlrBoot.h"
#ifdef PLR_DIRECT_USB
#include "PlrPool.h"
#endif
static int clearPrior(PlrBoot *b){
    if(!b->record)return !b->carve;
    unsigned equal=1;
    for(unsigned i=0;i<PLR_FW_BYTES;i++){
        if(b->record[i]!=b->last[i])equal=0;
        b->record[i]=0;
    }
    if(b->carve){
        for(unsigned i=0;i<PLR_CARVE_BYTES;i++){
            if(b->carve[i]!=b->lastCarve[i])equal=0;
            b->carve[i]=0;
        }
        b->carve=NULL;
    }else equal=0;
    b->record=NULL;
    if(!equal)b->transfer.ready=0;
    return equal;
}
int PlrBootDrop(PlrBoot *b,EFI_BOOT_SERVICES *bs){
    if(!b || !bs || b->producerActive)return 0;
    clearPrior(b);
    b->transfer.ready=0;
    if(!b->allocation.pending)return !b->journal.live;
    return b->journal.pages.owner==bs && PlrRollback(&b->allocation,PlrJournalOps(&b->journal)) && !b->journal.live;
}
int PlrBootPrepare(PlrBoot *b,EFI_BOOT_SERVICES *bs,PlrSpan xnu,PlrSpan video,UINT64 epoch,
                   const PlrSpec *spec,PlrStreamOps ops,uint8_t *tree,size_t len){
    if(!b || !bs || !bs->GetMemoryMap || !bs->AllocatePool || !bs->FreePool || !tree || !len ||
       !spec || !epoch || b->transfer.epoch || b->allocation.pending || b->record || b->carve)return 0;
    for(unsigned i=0;i<PLR_FW_COUNT;i++)b->spec[i]=spec[i];
    b->tree=tree;b->bytes=len;
    UINTN bytes=2048*128,key=0,stride=0;
    UINT32 version=0;
    EFI_MEMORY_DESCRIPTOR *map=NULL;
    if(EFI_ERROR(bs->AllocatePool(EfiLoaderData,bytes,(VOID **)&map)) || !map)return 0;
    EFI_STATUS status=bs->GetMemoryMap(&bytes,map,&key,&stride,&version);
    size_t count=EFI_ERROR(status)?0:PlrEfiMap(map,bytes,stride,version,b->descriptors,2048);
    if(EFI_ERROR(bs->FreePool(map)) || !count)return 0;
#ifdef PLR_DIRECT_USB
    // Limit only this selection copy. The final map remains the map returned by UEFI.
    if(!PlrPoolLimit(b->descriptors,count,xnu))return 0;
#endif
    if(!PlrJournalInit(&b->journal,PlrEfiOps(bs),xnu,video,epoch) ||
       !PlrAllocate(b->descriptors,count,xnu,video,epoch,b->spec,PlrJournalOps(&b->journal),&b->allocation))return 0;
#ifdef PLR_DIRECT_USB
    if(!PlrPoolCheck(&b->allocation)){PlrBootDrop(b,bs);return 0;}
#endif
    if(PlrReceive(&b->allocation,b->spec,ops,&b->transfer))return 1;
    // The caller closes the producer before invoking PlrBootDrop again.
    if(!b->producerActive)PlrBootDrop(b,bs);
    return 0;
}
/* Called for each GetMemoryMap key, including EFI_INVALID_PARAMETER retries.
 * No boot service, I/O or allocation is permitted after obtaining this map. */
int PlrBootFinish(PlrBoot *b,const void *map,size_t bytes,size_t stride,UINT32 version){
    if(!b || b->producerActive || !clearPrior(b) || !b->transfer.ready)return 0;
#ifdef PLR_DIRECT_USB
    if(!b->producerClosed)return 0;
#endif
#ifdef PLR_DIRECT_USB
    if(!PlrPoolCheck(&b->allocation))return 0;
#endif
    size_t n=PlrEfiMap(map,bytes,stride,version,b->descriptors,2048);
    uint8_t *ranges=PlrTreeCarveouts(b->tree,b->bytes);
    if(!ranges)return 0;
    size_t off=0;
    if(!n || !PlrTreeCommitAt(b->tree,b->bytes,b->descriptors,n,&b->allocation,b->spec,&b->transfer,&off))return 0;
    if(!PlrEncodeCarveouts(ranges,PLR_CARVE_BYTES,&b->allocation.plan)){
        for(unsigned i=0;i<PLR_FW_BYTES;i++)b->tree[off+i]=0;
        b->transfer.ready=0;
        return 0;
    }
    b->carve=ranges;
    for(unsigned i=0;i<PLR_CARVE_BYTES;i++)b->lastCarve[i]=ranges[i];
    b->record=b->tree+off;
    for(unsigned i=0;i<PLR_FW_BYTES;i++)b->last[i]=b->record[i];
    return 1;
}
