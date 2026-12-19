/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "PlrLifetime.h"
_Static_assert(PLR_RECEIPT_ROWS+PLR_FW_COUNT*PLR_RECEIPT_STRIDE<=PLR_RECEIPT_BYTES,"journal overflow");
_Static_assert(PLR_RECEIPT_OFFSET+PLR_RECEIPT_BYTES==PLR_ARGS_PAGE,"arguments layout");
static int span(PlrSpan r,uint64_t mask){
    return r.at && r.size && r.at<=UINT64_MAX-r.size && !((r.at|r.size)&mask);
}
static int cross(PlrSpan a,PlrSpan b){
    return a.at<b.at+b.size && b.at<a.at+a.size;
}
static int layout(PlrSpan x,PlrSpan v){
    return x.size==PLR_FW_XNU && span(x,PLR_FW_GRANULE-1) && span(v,0) && !cross(x,v);
}
static int candidate(PlrSpan a,PlrSpan x,PlrSpan v){
    return span(a,PLR_FW_GRANULE-1) && a.size<=(256ULL<<20) && !cross(a,x) && !cross(a,v);
}
#if !defined(PLR_RECEIPT_READER_ONLY)
int PlrJournalInit(PlrJournal *j,PlrPageOps pages,PlrSpan x,PlrSpan v,uint64_t epoch){
    if(!j || j->count || j->epoch || j->live || !pages.reserve || !pages.release ||
       !layout(x,v) || !epoch)return 0;
    j->pages=pages;j->xnu=x;j->video=v;j->epoch=epoch;
    return 1;
}
static int reserve(void *ctx,uint64_t at,uint64_t size){
    PlrJournal *j=ctx;
    PlrSpan a={at,size};
    if(!j || !j->epoch || j->count>=PLR_FW_COUNT || j->live!=((1ULL<<j->count)-1) ||
       !candidate(a,j->xnu,j->video))return 0;
    for(unsigned i=0;i<j->count;i++)if(cross(j->held[i],a))return 0;
    if(!j->pages.reserve(j->pages.owner,at,size))return 0;
    j->held[j->count]=a;
    j->live|=1ULL<<j->count;
    ++j->count;
    return 1;
}
static int release(void *ctx,uint64_t at,uint64_t size){
    PlrJournal *j=ctx;
    if(!j || !j->epoch || j->count>PLR_FW_COUNT)return 0;
    for(unsigned i=0;i<j->count;i++){
        if((j->live&(1ULL<<i)) && j->held[i].at==at && j->held[i].size==size){
            if(!j->pages.release(j->pages.owner,at,size))return 0;
            j->live&=~(1ULL<<i);
            return 1;
        }
    }
    return 0;
}
PlrPageOps PlrJournalOps(PlrJournal *j){
    if(!j || !j->epoch)return (PlrPageOps){0};
    return (PlrPageOps){j,reserve,release};
}

#endif

/* Boot args 2.2. Check the real page address against the XNU window, the
 * end of the kernel payload, the original ADT immediately after this page,
 * and the video span used during allocation. */
static int argsMatch(const uint8_t *a,uint64_t pa,PlrSpan x,PlrSpan v){
    if(!layout(x,v) || (pa&(PLR_FW_GRANULE-1)) || pa<x.at ||
       pa>x.at+x.size-PLR_ARGS_PAGE || PlrFwRead(a,2)!=2 || PlrFwRead(a+2,2)!=2 ||
       PlrFwRead(a+16,8)!=x.at || PlrFwRead(a+24,8)!=x.size ||
       PlrFwRead(a+0x478,8)!=x.size)return 0;
    uint64_t row=PlrFwRead(a+56,8),height=PlrFwRead(a+72,8);
    if(!PlrFwRead(a+40,8)){
        if(v.at!=PLR_PANEL_AT || v.size!=PLR_PANEL_LEN)return 0;
        for(unsigned i=40;i<88;i++)if(a[i])return 0;
    }else if(PlrFwRead(a+40,8)!=v.at || !row || !height || row>UINT64_MAX/height || row*height!=v.size)return 0;
    uint64_t va=PlrFwRead(a+8,8),top=PlrFwRead(a+32,8);
    uint64_t dt=PlrFwRead(a+0x60,8),len=PlrFwRead(a+0x68,4);
    return va && va<=UINT64_MAX-x.size && dt==va+(pa-x.at)+PLR_ARGS_PAGE &&
       len && len<=(16ULL<<20) && !(top&(PLR_FW_GRANULE-1)) && top<=x.at+x.size && top>=pa+PLR_ARGS_PAGE &&
       len<=top-(pa+PLR_ARGS_PAGE);
}
static uint32_t crc(const uint8_t *p){
    uint32_t x=UINT32_MAX;
    for(unsigned i=0;i<PLR_RECEIPT_BYTES;i++){
        if(i<PLR_RECEIPT_CRC || i>=PLR_RECEIPT_CRC+4)x^=p[i];
        for(unsigned j=0;j<8;j++)x=(x>>1)^(0xedb88320u&(0u-(x&1u)));
    }
    return ~x;
}
#if !defined(PLR_RECEIPT_READER_ONLY)
/* PlrSeal already rejects an overlapping/invalid map. Cross-check every
 * captured allocation against the final filtered EFI map, including splits. */
static int covered(PlrSpan span,const PlrDescriptor *m,size_t n,unsigned type){
    uint64_t start=span.at,end=span.at+span.size;
    while(start<end){
        uint64_t next=start;
        for(size_t i=0;i<n;i++){
            if(!m[i].length || m[i].start>UINT64_MAX-m[i].length ||
               ((m[i].start|m[i].length)&4095))return 0;
            uint64_t stop=m[i].start+m[i].length;
            if(stop<=start || m[i].start>=end)continue;
            if(m[i].type!=type)return 0;
            if(m[i].start<=start){
                if(next!=start)return 0;
                next=stop;
            }
        }
        if(next==start)return 0;
        start=next;
    }
    return 1;
}
int PlrWriteReceipt(const PlrJournal *j,const PlrAllocation *a,const PlrDescriptor *m,
                    size_t n,void *args,size_t bytes,uint64_t pa){
    if(!j || !a || !m || !n || n>2048 || !args || bytes!=PLR_ARGS_PAGE ||
       !j->epoch || j->count!=PLR_FW_COUNT || j->live!=PLR_RECEIPT_ALL ||
       a->pending!=PLR_RECEIPT_ALL || a->plan.epoch!=j->epoch || a->plan.count!=j->count ||
       j->xnu.at!=a->plan.xnuBase || j->xnu.size!=a->plan.xnuBytes ||
       !argsMatch(args,pa,j->xnu,j->video) || !covered(j->xnu,m,n,1))return 0;
    uint8_t *p=(uint8_t *)args+PLR_RECEIPT_OFFSET;
    unsigned nonzero=0;
    for(unsigned k=0;k<PLR_RECEIPT_BYTES;k++)nonzero|=p[k];
    uint8_t slot[PLR_FW_COUNT];
    uint64_t seen=0;
    for(unsigned k=0;k<j->count;k++){
        PlrSpan h=j->held[k];
        if(!candidate(h,j->xnu,j->video) || !covered(h,m,n,2))return 0;
        for(unsigned t=0;t<k;t++)if(cross(h,j->held[t]))return 0;
        unsigned i=0;
        for(;i<j->count;i++){
            const PLR_FW_RANGE *r=&a->plan.ranges[i];
            if(r->at!=h.at || r->bytes!=h.size)continue;
            if(r->slot!=i || r->use!=(i<PLR_FW_IMAGES?1u:2u) || (seen&(1ULL<<i)))return 0;
            slot[k]=(uint8_t)i;
            seen|=1ULL<<i;
            break;
        }
        if(i==j->count)return 0;
    }
    if(seen!=PLR_RECEIPT_ALL)return 0;
    if(nonzero){
        /* ExitBootServices retry. The successful page set cannot change. */
        PlrReceipt old;
        if(!PlrReadReceipt(args,bytes,pa,&old) || old.epoch!=j->epoch)return 0;
        for(unsigned k=0;k<j->count;k++)
            if(old.held[k].slot!=slot[k] || old.held[k].at!=j->held[k].at ||
               old.held[k].bytes!=j->held[k].size)return 0;
        return 1;
    }
    PlrFwWrite(p,8,PlrFwRead((const uint8_t *)args+40,8)?PLR_RECEIPT_TAG:0x325047524c50584eULL);PlrFwWrite(p+8,4,PLR_RECEIPT_BYTES);
    PlrFwWrite(p+12,4,j->count);PlrFwWrite(p+16,8,j->epoch);
    PlrFwWrite(p+24,8,pa);PlrFwWrite(p+32,8,j->xnu.at);PlrFwWrite(p+40,8,j->xnu.size);
    PlrFwWrite(p+48,8,j->video.at);PlrFwWrite(p+56,8,j->video.size);
    PlrFwWrite(p+64,8,j->live);
    for(unsigned k=0;k<j->count;k++){
        uint8_t *q=p+PLR_RECEIPT_ROWS+k*PLR_RECEIPT_STRIDE;
        PlrFwWrite(q,8,j->held[k].at);PlrFwWrite(q+8,8,j->held[k].size);
        PlrFwWrite(q+16,4,slot[k]);PlrFwWrite(q+20,4,slot[k]<PLR_FW_IMAGES?1:2);
    }
    PlrFwWrite(p+PLR_RECEIPT_CRC,4,crc(p));
    return 1;
}
#endif

int PlrReadReceipt(const void *args,size_t bytes,uint64_t pa,PlrReceipt *out){
    if(!args || !out || bytes!=PLR_ARGS_PAGE ||
       (uintptr_t)args>UINTPTR_MAX-bytes || (uintptr_t)out>UINTPTR_MAX-sizeof(*out) ||
       cross((PlrSpan){(uintptr_t)args,bytes},(PlrSpan){(uintptr_t)out,sizeof(*out)}))return 0;
    const uint8_t *p=(const uint8_t *)args+PLR_RECEIPT_OFFSET;
    PlrSpan x={PlrFwRead(p+32,8),PlrFwRead(p+40,8)};
    PlrSpan v={PlrFwRead(p+48,8),PlrFwRead(p+56,8)};
    uint64_t epoch=PlrFwRead(p+16,8);
    if(!epoch || !argsMatch(args,pa,x,v) || PlrFwRead(p,8)!=(PlrFwRead((const uint8_t *)args+40,8)?PLR_RECEIPT_TAG:0x325047524c50584eULL) ||
       PlrFwRead(p+8,4)!=PLR_RECEIPT_BYTES || PlrFwRead(p+12,4)!=PLR_FW_COUNT ||
       PlrFwRead(p+24,8)!=pa || PlrFwRead(p+64,8)!=PLR_RECEIPT_ALL ||
       PlrFwRead(p+PLR_RECEIPT_CRC,4)!=crc(p) || PlrFwRead(p+76,4))return 0;
    for(unsigned i=PLR_RECEIPT_ROWS+PLR_FW_COUNT*PLR_RECEIPT_STRIDE;i<PLR_RECEIPT_BYTES;i++)if(p[i])return 0;
    uint64_t seen=0;
    for(unsigned k=0;k<PLR_FW_COUNT;k++){
        const uint8_t *q=p+PLR_RECEIPT_ROWS+k*PLR_RECEIPT_STRIDE;
        unsigned i=(unsigned)PlrFwRead(q+16,4);
        PlrSpan h={PlrFwRead(q,8),PlrFwRead(q+8,8)};
        if(i>=PLR_FW_COUNT || (seen&(1ULL<<i)) || !candidate(h,x,v) ||
           PlrFwRead(q+20,4)!=(i<PLR_FW_IMAGES?1u:2u))return 0;
        seen|=1ULL<<i;
        for(unsigned t=0;t<k;t++){
            const uint8_t *r=p+PLR_RECEIPT_ROWS+t*PLR_RECEIPT_STRIDE;
            if(cross(h,(PlrSpan){PlrFwRead(r,8),PlrFwRead(r+8,8)}))return 0;
        }
    }
    out->epoch=epoch;out->xnu=x;out->video=v;out->physicalArgs=pa;
    for(unsigned k=0;k<PLR_FW_COUNT;k++){
        const uint8_t *q=p+PLR_RECEIPT_ROWS+k*PLR_RECEIPT_STRIDE;
        out->held[k]=(PLR_FW_RANGE){PlrFwRead(q,8),PlrFwRead(q+8,8),
                                  (uint32_t)PlrFwRead(q+16,4),(uint32_t)PlrFwRead(q+20,4)};
    }
    return 1;
}
