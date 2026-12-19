/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "PlrStream.h"
/* The caller is a trusted firmware component. The source only returns bytes,
 * never physical addresses or permission bits. Destination mappings must be
 * exclusive and must not be accessible to a DMA master. */
int PlrReceive(const PlrAllocation *v,const PlrSpec *s,PlrStreamOps ops,PlrTransfer *r){
    if(!v || !s || !r || !ops.map || !ops.read || !ops.sha || !ops.flush ||
       r->ready || r->epoch || v->pending!=((1ULL<<PLR_FW_COUNT)-1) ||
       v->plan.count!=PLR_FW_COUNT || !v->plan.epoch)return 0;
    r->epoch=v->plan.epoch;r->bytes=0;r->messages=0;
    uint8_t *dest[PLR_FW_COUNT];
    for(unsigned i=0;i<PLR_FW_COUNT;i++){
        PLR_FW_RANGE a=v->plan.ranges[i];
        if(a.slot!=i || a.use!=(i<PLR_FW_IMAGES?1u:2u) || a.bytes!=s[i].size ||
           !a.at || !a.bytes || a.bytes>(256ULL<<20) || a.at>UINT64_MAX-a.bytes ||
           (a.at|a.bytes)&(PLR_FW_GRANULE-1) || s[i].n>a.bytes ||
           ((i<PLR_FW_IMAGES)!=(s[i].n!=0)))return 0;
        dest[i]=ops.map(ops.ctx,i,a.at,a.bytes);
        uintptr_t at=(uintptr_t)dest[i];
        if(!at || at>UINTPTR_MAX-a.bytes || (at&(PLR_FW_GRANULE-1)))return 0;
        for(unsigned j=0;j<i;j++){
            PLR_FW_RANGE b=v->plan.ranges[j];
            if(a.at<b.at+b.bytes && b.at<a.at+a.bytes)return 0;
            if(at<(uintptr_t)dest[j]+b.bytes && (uintptr_t)dest[j]<at+a.bytes)return 0;
        }
    }
    for(unsigned i=0;i<PLR_FW_COUNT;i++){
        const PlrSpec *spec=s+i;
        for(uint64_t off=0;off<spec->n;){
            size_t chunk=spec->n-off;
            if(chunk>(4ULL<<20))chunk=4ULL<<20;
            if(!ops.read(ops.ctx,i,off,dest[i]+off,chunk))return 0;
            off+=chunk;r->bytes+=chunk;r->messages++;
        }
        if(i<PLR_FW_IMAGES){
            uint8_t sha[32]={0},diff=0;
            if(!ops.sha(dest[i],spec->n,sha))return 0;
            for(unsigned j=0;j<32;j++)diff|=sha[j]^spec->sha[j];
            if(diff)return 0;
        }
        for(size_t j=spec->n;j<spec->size;j++)dest[i][j]=0;
        if(!ops.flush(ops.ctx,i,dest[i],spec->size))return 0;
    }
    r->ready=1;
    return 1;
}
int PlrCommitReceived(uint8_t *tree,size_t bytes,const PlrDescriptor *m,size_t n,
                      const PlrAllocation *v,const PlrSpec *spec,const PlrTransfer *r){
    size_t slot=0;
    return PlrTreeCommitAt(tree,bytes,m,n,v,spec,r,&slot);
}
int PlrTreeCommitAt(uint8_t *tree,size_t bytes,const PlrDescriptor *m,size_t n,
                    const PlrAllocation *v,const PlrSpec *spec,const PlrTransfer *r,size_t *slot){
    if(!v || !spec || !r || r->ready!=1 || r->epoch!=v->plan.epoch)return 0;
    uint64_t sum=0,units=0;
    for(unsigned i=0;i<PLR_FW_IMAGES;i++){
        if(spec[i].n>(256ULL<<20))return 0;
        sum+=spec[i].n;units+=(spec[i].n+4194303)>>22;
    }
    if(r->bytes!=sum || r->messages!=units)return 0;
    return PlrWriteSlot(tree,bytes,m,n,v,spec,slot);
}
