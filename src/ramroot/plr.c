/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * D64AP immutable, segmented RAM block backend. Inputs must be lifetime-pinned
 * read-only spans. A decoder and scratch frame belong to a single disk.
 * No allocator, disk controller, UEFI protocol or persistent data path.
 */
#include "plr.h"
#include "decoder.h"
static uint32_t le32(const uint8_t *p){
    return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
}
static int eq(const uint8_t *a,const uint8_t *b,size_t n){
    uint8_t diff=0; for(size_t i=0;i<n;i++)diff|=a[i]^b[i];return diff==0;
}
static int digest(const struct plr_span *span,const struct plr_spec *spec,const struct vr_crypto *c){
    uint8_t h[32];
    return span->p && span->n && span->n==spec->n && span->n<=PLR_SEGMENT_MAX &&
        c->sha256(span->p,span->n,h) && eq(h,spec->hash,32);
}
static size_t index_bytes(const struct plr_plan *p){return ((size_t)p->frames*4+15)&~(size_t)15;}
size_t plr_workspace(const struct plr_plan *p){
    if(p!=&plr_OS && p!=&plr_SystemOS)return 0;
    return index_bytes(p)+PLR_FRAME+plr_z_bytes();
}
int plr_open(struct plr_disk *d,const struct plr_plan *p,const struct plr_input *src,
             void *memory,size_t available,const struct vr_crypto *c){
    if(!d)return PLR_BOUNDS;
    *d=(struct plr_disk){0};
    size_t need=plr_workspace(p);
    if(!src||!memory||!need||available<need||((uintptr_t)memory&15u)||
       !c||!c->sha256||!c->rsa3072_sha256)return PLR_BOUNDS;
    if(!p->bytes||p->bytes%VR_BLOCK_BYTES||p->frames!=(p->bytes+PLR_FRAME-1)/PLR_FRAME||
       !p->pieces||src->pieces!=p->pieces||p->pieces>PLR_MAX_SEGMENTS)return PLR_BAD_LAYOUT;
    if(!digest(&src->proof,&p->proof,c)||!digest(&src->index,&p->index,c))return PLR_IDENTITY;
    struct vr_view v;
    if(vr_open(src->proof.p,src->proof.n,plr_key,1,c,&v)!=VR_OK || v.image_bytes!=p->bytes ||
       !eq(v.image_sha256,p->sha256,32)||!eq(v.volume_uuid,p->uuid,16))return PLR_IDENTITY;
    size_t len=src->index.n;
    const uint8_t *table=src->index.p;
    if(len!=17u+8u*(size_t)p->frames || le32(table)!=0x184d2a5e || le32(table+4)!=len-8 ||
       le32(table+len-9)!=p->frames || table[len-5] || le32(table+len-4)!=0x8f92eab1)return PLR_BAD_LAYOUT;
    uint32_t next=0;
    uint32_t *offsets=(uint32_t*)memory;
    for(uint32_t k=0;k<p->pieces;k++){
        const struct plr_spec *s=&p->data[k];
        if(s->first!=next || !s->count || s->count>p->frames-next)return PLR_BAD_LAYOUT;
        if(!digest(&src->data[k],s,c))return PLR_IDENTITY;
        uint32_t pos=0;
        for(uint32_t j=0;j<s->count;j++,next++){
            const uint8_t *e=table+8+8*(size_t)next;
            uint32_t n=le32(e),raw=le32(e+4);
            uint64_t remain=p->bytes-(uint64_t)next*PLR_FRAME;
            if(!n||n>PLR_FRAME+2048 || n>s->n-pos || raw!=(remain<PLR_FRAME?remain:PLR_FRAME))return PLR_BAD_LAYOUT;
            offsets[next]=pos;pos+=n;
        }
        if(pos!=s->n)return PLR_BAD_LAYOUT;
    }
    if(next!=p->frames)return PLR_BAD_LAYOUT;
    uint8_t *frame=(uint8_t*)memory+index_bytes(p);
    void *dec=plr_z_init(frame+PLR_FRAME,plr_z_bytes());
    if(!dec)return PLR_BAD_LAYOUT;
    d->input=*src;d->crypto=*c;d->view=v;d->decoder=dec;d->frame=frame;
    d->offsets=offsets;d->cached=UINT32_MAX;d->plan=p;
    return PLR_OK;
}
static int decode(struct plr_disk *d,uint32_t frame){
    if(d->cached==frame)return PLR_OK;
    d->cached=UINT32_MAX;
    const struct plr_plan *p=d->plan;
    if(frame>=p->frames)return PLR_BOUNDS;
    uint32_t lo=0,hi=p->pieces;
    while(hi-lo>1){uint32_t m=lo+(hi-lo)/2;if(p->data[m].first<=frame)lo=m;else hi=m;}
    uint32_t at=d->offsets[frame],n=le32(d->input.index.p+8+8*(size_t)frame);
    const struct plr_span *s=&d->input.data[lo];
    uint64_t remain=p->bytes-(uint64_t)frame*PLR_FRAME;
    size_t need=remain<PLR_FRAME?(size_t)remain:PLR_FRAME;
    if(at>=s->n||!n||n>s->n-at||!plr_z_decode(d->decoder,d->frame,need,s->p+at,n))return PLR_CORRUPT;
    d->cached=frame;return PLR_OK;
}
int plr_io(struct plr_disk *d,int write,uint64_t sector,uint64_t count,
           plr_copy copy,void *ctx,uint64_t *done){
    if(!done)return PLR_BOUNDS;
    *done=0;
    if(write)return PLR_READONLY;
    if(!d||!d->plan||!copy||!count||sector>=d->view.image_bytes/PLR_SECTOR ||
       count>d->view.image_bytes/PLR_SECTOR-sector)return PLR_BOUNDS;
    if(__atomic_exchange_n(&d->busy,1,__ATOMIC_ACQUIRE))return PLR_BUSY;
    int status=PLR_OK;
    uint64_t at=sector*PLR_SECTOR,remaining=count*PLR_SECTOR;
    while(remaining){
        uint32_t fi=(uint32_t)(at/PLR_FRAME);
        status=decode(d,fi);if(status!=PLR_OK)break;
        size_t local=(size_t)(at%PLR_FRAME),n=PLR_FRAME-local;
        if(n>remaining)n=(size_t)remaining;
        /* Authenticate all touched pages before a single byte of this frame is exposed. */
        for(size_t j=local/VR_BLOCK_BYTES;j<=(local+n-1)/VR_BLOCK_BYTES;j++){
            if(vr_verify_block(&d->view,(uint64_t)fi*(PLR_FRAME/VR_BLOCK_BYTES)+j,
                    d->frame+j*VR_BLOCK_BYTES,VR_BLOCK_BYTES,&d->crypto)!=VR_OK){
                d->cached=UINT32_MAX;status=PLR_CORRUPT;break;
            }
        }
        if(status!=PLR_OK)break;
        size_t sent=copy(ctx,*done,d->frame+local,n);
        if(sent>n){status=PLR_COPY;break;}
        *done+=sent;
        if(sent!=n){status=PLR_COPY;break;}
        remaining-=n;at+=n;
    }
    __atomic_store_n(&d->busy,0,__ATOMIC_RELEASE);
    return status;
}
