/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "PlrReserve.h"
#define ALL ((1ULL<<PLR_FW_COUNT)-1)
#define ALIGN PLR_FW_GRANULE
enum { LoaderCode=1, LoaderData=2, Conventional=7 };
static int good(uint64_t p,uint64_t n){return n && p<=UINT64_MAX-n && !((p|n)&4095);}
static int overlap(uint64_t a,uint64_t n,uint64_t b,uint64_t m){return a<b+m && b<a+n;}
static int valid(const PlrDescriptor *map,size_t count){
    if(!map || !count || count>2048)return 0;
    for(size_t i=0;i<count;i++){
        if(!good(map[i].start,map[i].length))return 0;
        for(size_t j=0;j<i;j++)if(overlap(map[i].start,map[i].length,map[j].start,map[j].length))return 0;
    }
    return 1;
}
static int covers(const PlrDescriptor *m,size_t count,uint64_t p,uint64_t n,uint32_t type){
    if(!p || !good(p,n) || ((p|n)&(ALIGN-1)))return 0;
    uint64_t end=p+n;
    while(p<end){
        size_t i=0;
        for(;i<count;i++)if(m[i].type==type && m[i].start<=p && p<m[i].start+m[i].length)break;
        if(i==count)return 0;
        p=m[i].start+m[i].length;
    }
    return 1;
}
static int specOK(const PlrSpec *s){
    if(!s)return 0;
    for(unsigned i=0;i<PLR_FW_COUNT;i++){
        if(i<PLR_FW_IMAGES){
            if(!s[i].n || s[i].n>(256ULL<<20) || s[i].size!=((s[i].n+ALIGN-1)&~(uint64_t)(ALIGN-1)))return 0;
        }else if(s[i].n || s[i].size!=(i==PLR_FW_IMAGES?4ULL:256ULL)<<20)return 0;
    }
    return 1;
}
int PlrRollback(PlrAllocation *v,PlrPageOps ops){
    if(!v || !ops.release)return 0;
    for(unsigned i=PLR_FW_COUNT;i--;){
        PLR_FW_RANGE r=v->plan.ranges[i];
        if((v->pending&(1ULL<<i)) && ops.release(ops.owner,r.at,r.bytes))v->pending&=~(1ULL<<i);
    }
    return !v->pending;
}
int PlrAllocate(const PlrDescriptor *m,size_t count,PlrSpan window,PlrSpan video,uint64_t epoch,
                const PlrSpec *s,PlrPageOps ops,PlrAllocation *v){
    if(!v || v->pending || !epoch || !ops.reserve || !ops.release || !valid(m,count) || !specOK(s) ||
       !video.at || !video.size || video.at>UINT64_MAX-video.size || window.size!=PLR_FW_XNU ||
       overlap(window.at,window.size,video.at,video.size) || !covers(m,count,window.at,window.size,LoaderCode))return 0;
    PLR_FW_LAYOUT *p=&v->plan;
    p->epoch=epoch;p->xnuBase=window.at;p->xnuBytes=window.size;p->count=PLR_FW_COUNT;
    for(unsigned step=0;step<PLR_FW_COUNT;step++){
        unsigned i=PLR_FW_COUNT;
        uint64_t size=0;
        for(unsigned j=0;j<PLR_FW_COUNT;j++)if(!(v->pending&(1ULL<<j)) && s[j].size>size){i=j;size=s[j].size;}
        uint64_t candidate=0,best=UINT64_MAX;
        for(size_t k=0;k<count;k++){
            if(m[k].type!=Conventional || m[k].start>UINT64_MAX-(ALIGN-1))continue;
            uint64_t end=m[k].start+m[k].length;
            uint64_t at=(m[k].start+ALIGN-1)&~(uint64_t)(ALIGN-1);
            if(!at)at=ALIGN;
            while(at<end && end-at>=size){
                uint64_t stop=end,resume=end;
                for(unsigned j=0;j<=PLR_FW_COUNT;j++){
                    if(j<PLR_FW_COUNT && !(v->pending&(1ULL<<j)))continue;
                    uint64_t a=j==PLR_FW_COUNT?video.at:p->ranges[j].at;
                    uint64_t b=a+(j==PLR_FW_COUNT?video.size:p->ranges[j].bytes);
                    if(b>at && a<stop){stop=a;resume=b;}
                }
                if(stop>=at && stop-at>=size && stop-at-size<best){candidate=at;best=stop-at-size;}
                if(resume>=end || resume>UINT64_MAX-(ALIGN-1))break;
                at=(resume+ALIGN-1)&~(uint64_t)(ALIGN-1);
            }
        }
        if(!candidate || !ops.reserve(ops.owner,candidate,size)){
            PlrRollback(v,ops);return 0;
        }
        p->ranges[i]=(PLR_FW_RANGE){candidate,size,i,i<PLR_FW_IMAGES?1u:2u};
        v->pending|=1ULL<<i;
    }
    return 1;
}
/* No allocation or firmware callback during the final memory-map check. */
int PlrSeal(const PlrDescriptor *m,size_t n,const PlrAllocation *v,const PlrSpec *s,uint8_t *w,size_t len){
    if(!v || v->pending!=ALL || !valid(m,n) || !specOK(s) || !w || len!=PLR_FW_BYTES)return 0;
    const PLR_FW_LAYOUT *p=&v->plan;
    if(!p->epoch || p->count!=PLR_FW_COUNT || p->xnuBytes!=PLR_FW_XNU ||
       !covers(m,n,p->xnuBase,p->xnuBytes,LoaderCode))return 0;
    for(size_t j=0;j<len;j++)if(w[j])return 0;
    uint64_t sum=0;
    for(unsigned i=0;i<PLR_FW_COUNT;i++){
        PLR_FW_RANGE r=p->ranges[i];
        if(r.slot!=i || r.use!=(i<PLR_FW_IMAGES?1u:2u) || r.bytes!=s[i].size ||
           !covers(m,n,r.at,r.bytes,LoaderData))return 0;
        for(unsigned j=0;j<i;j++)if(overlap(r.at,r.bytes,p->ranges[j].at,p->ranges[j].bytes))return 0;
        sum+=s[i].n;
    }
    PlrFwWrite(w,8,PLR_FW_TAG);PlrFwWrite(w+8,4,PLR_FW_VERSION);PlrFwWrite(w+12,4,len);
    PlrFwWrite(w+16,4,ALIGN);PlrFwWrite(w+20,4,p->count);PlrFwWrite(w+24,8,p->epoch);
    PlrFwWrite(w+32,8,p->xnuBase);PlrFwWrite(w+40,8,p->xnuBytes);PlrFwWrite(w+48,8,sum);
    for(unsigned i=0;i<PLR_FW_COUNT;i++){
        const PLR_FW_RANGE r=p->ranges[i];
        uint8_t *q=w+PLR_FW_HEADER+PLR_FW_STRIDE*i;
        PlrFwWrite(q,8,r.at);PlrFwWrite(q+8,8,r.bytes);PlrFwWrite(q+16,8,s[i].n);
        PlrFwWrite(q+24,4,i);PlrFwWrite(q+28,4,r.use);
        if(i<PLR_FW_IMAGES)for(unsigned j=0;j<32;j++)q[32+j]=s[i].sha[j];
    }
    PlrFwWrite(w+PLR_FW_CRC_AT,4,PlrFwCrc(w));
    return 1;
}
