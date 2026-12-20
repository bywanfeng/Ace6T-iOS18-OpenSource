/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Synthetic local receipts for a completely offline owner. Addresses here are
 * numeric test inputs, never dereferenced, never routes for a phone. */
#include "PlrC11Memshare.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MB 1048576u
#define PROOF (PlrMsDynamic | PlrMsPinned | PlrMsDmaReachable | PlrMsMapChecked)
#define AP PlrMsAp
#define MSS PlrMsMss
static const PlrMsSource peer = {4, 77, 1000, 2000, 1, 93, 1667, 334, 0x34, 0x101};
static const PlrMsRange unavailable[] = {{0xd0000000u, 3*MB},{0xd1000000u,4*MB}};
static const PlrMsWindow windows[] = {
    {{0xe0000000,5*MB}, 4, 55, 91, 1, PROOF},
    {{0xe0800000,3*MB}, 4, 55, 92, 5, PROOF | PlrMsQmcPool},
    {{0xe1000000,4*MB}, 4, 55, 93, 6, PROOF},
    {{0xe1800000,1*MB}, 4, 55, 94, 7, PROOF},
    {{0xe2000000,1*MB}, 4, 55, 95, 8, PROOF}
};
typedef struct { uint8_t buf[48]; size_t n; } Packet;

static void field(Packet *p, unsigned tag, uint32_t value) {
    assert(p->n+7 <= sizeof(p->buf));
    const uint8_t tlv[]={ (uint8_t)tag,4,0,(uint8_t)value,(uint8_t)(value>>8),
                           (uint8_t)(value>>16),(uint8_t)(value>>24) };
    memcpy(p->buf+p->n,tlv,sizeof(tlv)); p->n+=sizeof(tlv);
}
static Packet request(unsigned op, unsigned txn, uint32_t client, uint32_t bytes, uint32_t seq,
                      uint64_t addr, uint32_t processor, int contiguous) {
    Packet p = {{0,(uint8_t)txn,(uint8_t)(txn>>8),(uint8_t)op,0,0,0},7};
    switch (op) {
        case PlrMsAlloc: {
            field(&p,1,bytes); field(&p,2,client); field(&p,3,processor); field(&p,4,seq);
            if (contiguous >= 0) {
                const uint8_t tail[]={16,1,0,(uint8_t)contiguous};
                memcpy(p.buf+p.n,tail,sizeof(tail)); p.n+=sizeof(tail);
            }
            break;
        }
        case PlrMsFree: {
            p.buf[p.n++]=1; p.buf[p.n++]=13; p.buf[p.n++]=0; p.buf[p.n++]=1;
            for (unsigned i=0;i<8;i++) p.buf[p.n++]=(uint8_t)(addr>>(8*i));
            for (unsigned i=0;i<4;i++) p.buf[p.n++]=(uint8_t)(bytes>>(8*i));
            field(&p,16,client); field(&p,17,processor);
            break;
        }
        default: field(&p,1,client); field(&p,16,processor); break;
    }
    p.buf[5]=(uint8_t)(p.n-7);
    return p;
}

static PlrMsReceipt receipt(PlrMsPlan plan, uint64_t loan) {
    PlrMsReceipt r = {plan,plan.range,loan,plan.source.observed, AP,AP,7,PROOF};
    if (plan.client==5) r.evidence |= PlrMsQmcPool;
    if (plan.op==PlrMsAlloc) {
        r.pages.bytes=(plan.bytes+4095u)&~4095u;
        r.to=plan.owners; r.permission=6;
        r.evidence|=PlrMsZeroed|PlrMsCoherent|PlrMsAssigned;
        if (plan.client!=1) r.evidence|=PlrMsRegistered;
    } else if (plan.op==PlrMsFree) {
        r.from=plan.owners;
        r.evidence|=PlrMsQuiesced|PlrMsReturned|PlrMsReleased;
        if (plan.client!=1) r.evidence|=PlrMsUnregistered;
    } else {
        /* Report only measured capacity, smaller than every configured pool. */
        r.pages.bytes=4096;
        r.evidence|=PlrMsMeasured;
    }
    return r;
}

static void start(PlrMsState *s) {
    memset(s,0,sizeof(*s));
    assert(plr_ms_bind(s,&peer,windows,PlrMsSlots,unavailable,2));
}
static PlrMsPlan begin(PlrMsState *s, Packet q) {
    PlrMsPlan plan;
    assert(plr_ms_begin(s,&peer,q.buf,q.n,&plan));
    assert(plan.ticket && plan.client && plan.transaction);
    return plan;
}
static PlrMsReply respond(PlrMsState *s, const PlrMsPlan *plan, const PlrMsReceipt *r) {
    PlrMsReply out;
    assert(plr_ms_finish(s,&peer,plan->ticket,r,&out)==(r ? PlrMsSuccess : PlrMsFailure));
    assert(out.size == (!r || plan->op==PlrMsFree ? 14 : plan->op==PlrMsAlloc ? 37 : 21));
    assert(out.data[0]==2 && out.data[3]==plan->op && out.data[4]==0);
    assert(out.data[1]==(uint8_t)plan->transaction && out.data[2]==(plan->transaction>>8));
    assert(out.data[5]+7==out.size && !out.data[6]);
    assert(out.data[7]==2 && out.data[8]==4 && !out.data[9]);
    assert(out.data[10]==!r && !out.data[11] && out.data[12]==(!r ? (plan->op==0x22 ? 2 : 3) : 0));
    assert(!out.data[13] && !s->pending.ticket);
    for (size_t i=out.size;i<sizeof(out.data);i++) assert(!out.data[i]);
    return out;
}

/* Valid host vectors for the independent C11 codec. ctypes in memory only.
 * No raw SDU printing or storage. Six cases per client, only synthetic data. */
void ms_vector(unsigned index, uint8_t req[39], uint8_t resp[37]) {
    assert(index < 30);
    static const uint32_t ops[]={0x24,0x22,0x23};
    const unsigned pos=index/6;
    const PlrMsWindow w=windows[pos];
    const uint32_t client=w.client, wanted=8193, sequence=0x80403020;
    const int success=(index%6)<3;
    const uint32_t op=ops[index%3];
    PlrMsState s;
    start(&s);
    if (op==PlrMsFree) {
        PlrMsPlan prior=begin(&s,request(PlrMsAlloc,1,client,wanted,sequence,0,0,1));
        PlrMsReceipt ok=receipt(prior,42);
        (void)respond(&s,&prior,&ok);
    }
    Packet packet=request(op,0x2324,client,wanted,sequence,w.region.base,0,1);
    PlrMsPlan p=begin(&s,packet);
    assert(p.op==op && p.client==client && p.transaction==0x2324);
    assert(p.owners==(client==1?MSS:AP|MSS));
    assert(p.bytes==(op==PlrMsQuery?0:wanted));
    assert(p.sequence==(op==PlrMsQuery?0:sequence));
    PlrMsReceipt ok=receipt(p,op==PlrMsQuery?0:42);
    PlrMsReply reply=respond(&s,&p,success?&ok:NULL);
    memcpy(req,packet.buf,packet.n);
    memcpy(resp,reply.data,reply.size);
    assert(s.slots[pos].loanId==(((success && op==0x22) || (!success && op==0x23)) ? 42u:0u));
    assert(!plr_ms_begin(&s,&peer,packet.buf,packet.n,&p));
    assert(plr_ms_finish(&s,&peer,ok.forPlan.ticket,&ok,&reply)==PlrMsDrop && reply.size==0);
}

#ifndef PLR_VECTOR_ONLY
static unsigned rejected;
static void deny(PlrMsState *s,const PlrMsSource *route,Packet q) {
    PlrMsPlan p={0};
    assert(!plr_ms_begin(s,route,q.buf,q.n,&p));
    assert(!p.ticket);
    ++rejected;
}
static void test_bind(void) {
    PlrMsState s={0};
    PlrMsWindow w[PlrMsSlots];
    PlrMsRange blocked=unavailable[0];
    PlrMsSource route=peer;
#define BAD_BIND(COND) do { assert(!(COND)); ++rejected; } while (0)
    BAD_BIND(plr_ms_bind(NULL,&peer,windows,1,unavailable,2));
    BAD_BIND(plr_ms_bind(&s,NULL,windows,1,unavailable,2));
    BAD_BIND(plr_ms_bind(&s,&peer,NULL,1,unavailable,2));
    BAD_BIND(plr_ms_bind(&s,&peer,windows,0,unavailable,2));
    BAD_BIND(plr_ms_bind(&s,&peer,windows,PlrMsSlots+1,unavailable,2));
    BAD_BIND(plr_ms_bind(&s,&peer,windows,1,NULL,1));
    BAD_BIND(plr_ms_bind(&s,&peer,windows,1,unavailable,0));
    BAD_BIND(plr_ms_bind(&s,&peer,windows,1,unavailable,(size_t)-1));
    BAD_BIND(plr_ms_bind(&s,&s.source,windows,1,unavailable,2));
#define BAD_WINDOW(MOD) do { memcpy(w,windows,sizeof(w)); MOD; \
    BAD_BIND(plr_ms_bind(&s,&peer,w,PlrMsSlots,unavailable,2)); } while (0)
    BAD_WINDOW(w[1].generation--);
    BAD_WINDOW(w[1].client=2);
    BAD_WINDOW(w[0].client=0);
    BAD_WINDOW(w[2].client=1);
    BAD_WINDOW(w[1].region.base=w[0].region.base+4*MB);
    BAD_WINDOW(w[1].region.base+=4096);
    BAD_WINDOW(w[2].region.base+=1);
    BAD_WINDOW(w[2].region.base=0);
    BAD_WINDOW(w[3].region.base=0x100000000ULL);
    BAD_WINDOW(w[3].region.base=0xfffff000ULL);
    BAD_WINDOW(w[3].region.base=~4095ULL);
    BAD_WINDOW(w[0].region.base=0x84a00000);
    BAD_WINDOW(w[0].region.base=0x99590000);
    BAD_WINDOW(w[0].region.base=unavailable[0].base);
    BAD_WINDOW(w[0].region.bytes=0);
    BAD_WINDOW(w[1].region.bytes=17*MB);
    BAD_WINDOW(w[2].region.bytes+=1);
    BAD_WINDOW(w[3].region.bytes+=4096);
    BAD_WINDOW(w[4].region.bytes=~4095ULL);
    BAD_WINDOW(w[2].evidence|=PlrMsQmcPool);
    BAD_WINDOW(w[1].evidence=PROOF);
    BAD_WINDOW(w[2].mapId++);
    BAD_WINDOW(w[2].windowId=0);
    BAD_WINDOW(w[2].windowId=w[1].windowId);
    for (uint32_t k=1;k<=PlrMsQmcPool;k*=2) BAD_WINDOW(w[1].evidence^=k);
    blocked.bytes=~4095ULL;
    BAD_BIND(plr_ms_bind(&s,&peer,windows,1,&blocked,1));
    blocked=windows[1].region;
    BAD_BIND(plr_ms_bind(&s,&peer,windows,2,&blocked,1));
#define BAD_SOURCE(MOD) do { route=peer; MOD; BAD_BIND(plr_ms_bind(&s,&route,windows,1,unavailable,2)); } while (0)
    BAD_SOURCE(route.session=0);
    BAD_SOURCE(route.generation=0);
    BAD_SOURCE(route.observed=0);
    BAD_SOURCE(route.observed=route.expires);
    BAD_SOURCE(route.localPort=0);
    BAD_SOURCE(route.peerPort=0);
    BAD_SOURCE(route.node=0);
    BAD_SOURCE(route.node=~0u);
    BAD_SOURCE(route.peerPort=0xfffffffeu);
    BAD_SOURCE(route.edge=2);
    BAD_SOURCE(route.edge=13);
    BAD_SOURCE(route.service=14);
    BAD_SOURCE(route.instance=1);
    start(&s);
    BAD_BIND(plr_ms_bind(&s,&peer,windows,1,unavailable,2));
    memcpy(w,windows,sizeof(w));
    route=peer; route.generation++;
    w[0].generation=route.generation;
    BAD_BIND(plr_ms_bind(&s,&route,w,1,unavailable,2));
    route.session++;
    assert(plr_ms_bind(&s,&route,w,1,unavailable,2));
    BAD_BIND(plr_ms_bind(&s,&peer,windows,1,unavailable,2));
#undef BAD_SOURCE
#undef BAD_WINDOW
#undef BAD_BIND
}
static void test_wire(void) {
    PlrMsState s;
    PlrMsSource src;
    PlrMsPlan p;
    Packet packet=request(0x22,7,6,4096,0,0,0,1);
    start(&s);
    for (size_t n=0;n<packet.n;n++) {
        Packet q=packet;
        q.n=n;
        deny(&s,&peer,q);
    }
    deny(&s,NULL,packet);
    assert(!plr_ms_begin(&s,&peer,NULL,packet.n,&p));
    assert(!plr_ms_begin(&s,&peer,packet.buf,packet.n,&s.pending));
    assert(!plr_ms_begin(&s,&peer,(const uint8_t *)&s,packet.n,&p));
    assert(!plr_ms_begin(&s,&peer,packet.buf,(size_t)-1,&p));
    assert(!plr_ms_begin(&s,&peer,packet.buf,packet.n,NULL));
#define BAD_ROUTE(MOD) do { src=peer; MOD; deny(&s,&src,packet); } while (0)
    BAD_ROUTE(src.generation++);
    BAD_ROUTE(src.session++);
    BAD_ROUTE(src.node++);
    BAD_ROUTE(src.peerPort++);
    BAD_ROUTE(src.localPort++);
    BAD_ROUTE(src.service++);
    BAD_ROUTE(src.instance++);
    BAD_ROUTE(src.edge++);
    BAD_ROUTE(src.observed--);
    BAD_ROUTE(src.expires++);
#undef BAD_ROUTE
#define BAD_PACKET(MOD) do { Packet q=packet; MOD; deny(&s,&peer,q); } while (0)
    BAD_PACKET(q.buf[0]=2);
    BAD_PACKET(q.buf[0]=4);
    BAD_PACKET(q.buf[1]=0);
    BAD_PACKET(q.buf[3]=0x25);
    BAD_PACKET(q.buf[4]=1);
    BAD_PACKET(q.buf[5]--);
    BAD_PACKET(q.buf[6]=255);
    BAD_PACKET(q.buf[7]=2);
    BAD_PACKET(q.buf[7]=0);
    BAD_PACKET(q.buf[7]=5);
    BAD_PACKET(q.buf[8]=255);
    BAD_PACKET(q.buf[9]=255);
    BAD_PACKET(q.buf[35]=17);
    BAD_PACKET(q.buf[38]=2);
    BAD_PACKET(q.buf[38]=255);
    BAD_PACKET(q.buf[5]=31; q.n=38; q.buf[36]=0);
    BAD_PACKET(q.buf[5]=29; q.n=36);
    BAD_PACKET(q.buf[5]=30; q.n=37);
    BAD_PACKET(q.buf[5]=21; q.n=28);
    BAD_PACKET(q.buf[5]=35; q.n=42; q.buf[35]=17; q.buf[36]=4);
#undef BAD_PACKET
    for (unsigned i=0;i<11;i++) {
        if (i==1 || (i>=5 && i<=8)) continue;
        deny(&s,&peer,request(0x22,7,i,4096,1,0,0,-1));
        deny(&s,&peer,request(0x24,7,i,0,0,0,0,-1));
    }
    for (unsigned op=0x22;op<=0x24;op++) deny(&s,&peer,request(op,7,6,4096,1,0,1,0));
    deny(&s,&peer,request(0x22,7,6,0,1,0,0,0));
    deny(&s,&peer,request(0x22,7,6,~0u,1,0,0,0));
    deny(&s,&peer,request(0x22,7,6,4*MB+1,1,0,0,0));
    deny(&s,&peer,request(0x22,8,5,16*MB,1,0,0,-1)); /* only 3 MiB verified */
    Packet noProcessor=request(0x24,7,1,0,0,0,0,0);
    noProcessor.buf[5]=7; noProcessor.n=14;
    deny(&s,&peer,noProcessor);
    /* TLVs may arrive in another order. */
    uint8_t swap[7];
    memcpy(swap,packet.buf+28,7);
    memcpy(packet.buf+28,packet.buf+7,7);
    memcpy(packet.buf+7,swap,7);
    p=begin(&s,packet);
    assert(p.client==6 && p.bytes==4096 && p.sequence==0);
    (void)respond(&s,&p,NULL);
    deny(&s,&peer,packet);
}

static void test_receipts(void) {
    PlrMsState pristine;
    start(&pristine);
    PlrMsPlan plan=begin(&pristine,request(0x22,7,5,12345,1,0,0,1));
    PlrMsReceipt ok=receipt(plan,9);
    PlrMsReply reply;
    PlrMsState s;
    PlrMsSource src=peer;
#define REJECT(MOD) do { s=pristine; PlrMsReceipt r=ok; MOD; memset(&reply,0xaa,sizeof(reply)); \
    assert(plr_ms_finish(&s,&peer,plan.ticket,&r,&reply)==PlrMsDrop); \
    assert(!reply.size && !reply.data[0] && !reply.data[36] && s.blocked); \
    assert(plr_ms_finish(&s,&peer,plan.ticket,&ok,&reply)==PlrMsDrop); ++rejected; } while (0)
    REJECT(r.pages.base=0);
    REJECT(r.pages.base+=1);
    REJECT(r.pages.base-=4096);
    REJECT(r.pages.base+=plan.range.bytes);
    REJECT(r.pages.base=~4095ULL);
    REJECT(r.pages.bytes=~4095ULL);
    REJECT(r.pages.bytes=0);
    REJECT(r.pages.bytes=plan.bytes);
    REJECT(r.pages.bytes+=4096);
    REJECT(r.forPlan.source.generation--);
    REJECT(r.forPlan.source.node++);
    REJECT(r.forPlan.source.session++);
    REJECT(r.forPlan.source.observed--);
    REJECT(r.forPlan.source.expires++);
    REJECT(r.forPlan.windowId++);
    REJECT(r.forPlan.mapId++);
    REJECT(r.forPlan.client++);
    REJECT(r.forPlan.transaction++);
    REJECT(r.forPlan.sequence++);
    REJECT(r.forPlan.ticket++);
    REJECT(r.forPlan.bytes++);
    REJECT(r.forPlan.owners=MSS);
    REJECT(r.forPlan.op=0x24);
    REJECT(r.forPlan.range.base+=4096);
    REJECT(r.forPlan.range.bytes+=4096);
    REJECT(r.completed--);
    REJECT(r.completed++);
    REJECT(r.from=MSS);
    REJECT(r.to=MSS);
    REJECT(r.permission=7);
    REJECT(r.evidence=0);
    REJECT(r.loanId=0);
    for (uint32_t mask=1;mask<=PlrMsRegistered;mask*=2) REJECT(r.evidence^=mask);
    s=pristine; src.observed--;
    assert(!plr_ms_finish(&s,&src,plan.ticket,&ok,&reply) && !reply.size);
    src=peer; src.generation++;
    assert(!plr_ms_finish(&s,&src,plan.ticket,&ok,&reply) && !reply.size);
    assert(!plr_ms_finish(&s,&peer,plan.ticket+1,&ok,&reply));
    assert(!plr_ms_finish(&s,&peer,plan.ticket,&ok,(PlrMsReply *)&s));
    assert(!plr_ms_finish(&s,&peer,plan.ticket,&ok,(PlrMsReply *)&ok));
    assert(s.pending.ticket==plan.ticket);
    src=peer; src.observed=src.expires;
    assert(!plr_ms_finish(&s,&src,plan.ticket,&ok,&reply) && !reply.size && s.blocked);
    assert(!plr_ms_finish(&s,&peer,plan.ticket,&ok,&reply));
    s=pristine; plr_ms_invalidate(&s);
    assert(!plr_ms_finish(&s,&peer,plan.ticket,&ok,&reply));
    (void)respond(&pristine,&plan,&ok);
    plan=begin(&pristine,request(0x23,8,5,12345,0,ok.pages.base,0,-1));
    ok=receipt(plan,9);
    REJECT(r.from=MSS);
    REJECT(r.to=MSS);
    REJECT(r.loanId++);
    REJECT(r.permission=6);
    REJECT(r.pages.base+=4096);
    REJECT(r.evidence^=PlrMsUnregistered);
    REJECT(r.evidence^=PlrMsQuiesced);
    REJECT(r.evidence^=PlrMsReturned);
    REJECT(r.evidence^=PlrMsReleased);
    assert(s.slots[1].loanId==9);
    (void)respond(&pristine,&plan,&ok);
    plan=begin(&pristine,request(0x24,9,5,0,0,0,0,0));
    ok=receipt(plan,0);
    REJECT(r.loanId++);
    REJECT(r.pages.bytes=0);
    REJECT(r.to=AP|MSS);
    REJECT(r.evidence^=PlrMsMeasured);
    REJECT(r.pages.bytes=16*MB);
    (void)respond(&pristine,&plan,&ok);
#undef REJECT
}

static void lifecycle(void) {
    PlrMsState s;
    start(&s);
    PlrMsWindow w=windows[0];
    PlrMsSource later=peer;
    later.generation++; later.session++; w.generation=later.generation;
    Packet alloc=request(0x22,1,1,8193,12,0,0,-1);
    PlrMsPlan p=begin(&s,alloc);
    PlrMsReceipt r=receipt(p,1);
    deny(&s,&peer,request(0x24,2,5,0,0,0,0,0));
    assert(!plr_ms_bind(&s,&later,&w,1,unavailable,2));
    (void)respond(&s,&p,&r);
    assert(!plr_ms_bind(&s,&later,&w,1,unavailable,2));
    const uint64_t base=r.pages.base;
    deny(&s,&peer,request(0x22,2,1,8193,12,0,0,-1));
    deny(&s,&peer,request(0x24,3,1,0,0,0,0,0));
    deny(&s,&peer,request(0x23,4,1,8192,0,base,0,-1));
    deny(&s,&peer,request(0x23,5,1,8193,0,base+1,0,-1));
    deny(&s,&peer,request(0x23,6,1,8193,0,base+(1ULL<<32),0,-1));
    deny(&s,&peer,request(0x23,7,5,8193,0,base,0,-1));
    Packet free1=request(0x23,8,1,8193,0,base,0,-1);
    Packet q=free1; q.buf[10]=2; deny(&s,&peer,q);
    q=free1; q.buf[10]=0; deny(&s,&peer,q);
    q=free1; q.buf[5]-=7; q.n-=7; deny(&s,&peer,q);
    q=free1; q.buf[23]=17; deny(&s,&peer,q);
    p=begin(&s,free1);
    (void)respond(&s,&p,NULL);
    assert(s.slots[0].loanId==1);
    deny(&s,&peer,free1);
    free1.buf[1]++;
    p=begin(&s,free1);
    r=receipt(p,1);
    (void)respond(&s,&p,&r);
    assert(!s.slots[0].loanId && !s.slots[0].base);
    free1.buf[1]++;
    deny(&s,&peer,free1);
    alloc.buf[1]=11; deny(&s,&peer,alloc); /* repeated client sequence */
    alloc=request(0x22,12,1,8193,13,0,0,0);
    p=begin(&s,alloc);
    assert(p.range.base==base+12288);
    PlrMsState copy=s;
    r=receipt(p,1);
    PlrMsReply out;
    assert(!plr_ms_finish(&copy,&peer,p.ticket,&r,&out) && copy.blocked);
    copy=s;
    r=receipt(p,2); r.pages.base=base;
    assert(!plr_ms_finish(&copy,&peer,p.ticket,&r,&out) && copy.blocked);
    r=receipt(p,2);
    (void)respond(&s,&p,&r);
    free1.buf[1]=13; deny(&s,&peer,free1);
    p=begin(&s,request(0x23,14,1,8193,0,r.pages.base,0,-1));
    r=receipt(p,2);
    (void)respond(&s,&p,&r);
    assert(plr_ms_bind(&s,&later,&w,1,unavailable,2));
    deny(&s,&peer,alloc);
    /* A full verified committed slot allows no second grant in this generation. */
    start(&s);
    p=begin(&s,request(0x22,1,5,3*MB,0,0,0,-1));
    r=receipt(p,1);
    (void)respond(&s,&p,&r);
    p=begin(&s,request(0x23,2,5,3*MB,0,r.pages.base,0,-1));
    r=receipt(p,1);
    (void)respond(&s,&p,&r);
    deny(&s,&peer,request(0x22,3,5,4096,1,0,0,0));
    /* Exercise every transaction ID, including a 16-bit wrap attempt. */
    start(&s);
    for (unsigned txn=1;txn<=65535;txn++) {
        p=begin(&s,request(0x24,txn,1,0,0,0,0,0));
        r=receipt(p,0);
        (void)respond(&s,&p,&r);
    }
    for (unsigned txn=0;txn<=65535;txn++) deny(&s,&peer,request(0x24,txn,1,0,0,0,0,0));
}

/* A real allocator owns only this host buffer. Numerical bus addresses
 * never become pointers. Both red zones and all rounded bytes are checked.
 * Do not mistake this local provider for secure assignment evidence. */
static void ram_fixture(void) {
    const size_t room=3*MB;
    const size_t guard=4096;
    uint8_t *memory=(uint8_t *)malloc(room+2*guard);
    assert(memory);
    memset(memory,0xa5,room+2*guard);
    PlrMsState s;
    start(&s);
    const uint32_t length=(uint32_t)room-1;
    PlrMsPlan claim=begin(&s,request(0x22,30,5,length,85,0,0,1));
    PlrMsReceipt grant=receipt(claim,11);
    assert(grant.pages.bytes==room && grant.pages.base==windows[1].region.base);
    memset(memory+guard,0,room);
    (void)respond(&s,&claim,&grant);
    for (size_t i=0; i<room; ++i) assert(!memory[guard+i]);
    /* Only the synthetic borrower's wire byte count can be used. */
    memset(memory+guard,0x73,length);
    assert(!memory[guard+length]);
    PlrMsPlan release=begin(&s,request(0x23,31,5,length,0,grant.pages.base,0,-1));
    PlrMsReceipt returned=receipt(release,11);
    assert(release.loanId==grant.loanId && release.range.bytes==room);
    for (size_t i=0; i<guard; ++i) {
        assert(memory[i]==0xa5);
        assert(memory[guard+room+i]==0xa5);
    }
    free(memory);
    (void)respond(&s,&release,&returned);
    assert(!s.slots[1].loanId && !s.slots[1].base);
}

int main(void) {
    for (unsigned i=0;i<30;i++) {
        uint8_t req[39],response[37];
        ms_vector(i,req,response);
    }
    test_bind(); test_wire(); test_receipts(); lifecycle(); ram_fixture();
    printf("PASS isolated C11 Memshare, 30 request/response pairs, 65535 transactions,"
           " %u counted refusals, state %zu bytes off-stack\n",rejected,sizeof(PlrMsState));
    return 0;
}
#endif
