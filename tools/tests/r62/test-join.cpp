// SPDX-License-Identifier: BSD-2-Clause-Patent
// Synthetic envelopes and RAM-only TCL/WBM. No radio, secrets or association.
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
constexpr unsigned kEtherHeader=14, kEapolKeyHeader=99, kTxEntries=32;
uint16_t be16(const uint8_t* p){return uint16_t((uint16_t(p[0])<<8)|p[1]);}
using Packet=std::array<uint8_t,kEtherHeader+kEapolKeyHeader>;
static Packet packet(unsigned kind, unsigned n, unsigned tag=1) {
    Packet p{};
    p[12]=0x88;p[13]=0x8e;
    auto msg=p.data()+14;
    msg[0]=2;msg[1]=3;msg[3]=95;msg[4]=2;msg[5]=kind>>8;msg[6]=kind&255;
    msg[16]=n;msg[17]=tag;
    return p;
}
// Only the I/O boundary is synthetic. Compile the staged slot selection,
// frame assembly, descriptor write, pending bitmap and return path together.
constexpr unsigned kTclRing=0,kTxReturnRing=1024,kTxBuffer=2048,kTxSlotBytes=2048;
constexpr unsigned kTclHead=40,kTxReturnHead=80;
unsigned ceShadow(unsigned n){return n;}
void cleanWlanDma(void*,unsigned){}
void invalidateWlanReceive(const void*,unsigned){}
void PE_parse_boot_argn(const char*,void*,unsigned){}
struct Ring {
    std::vector<Packet> in;
    uint32_t txHead=0,txPending=0,txReturnTail=0,m4Cookie=0,m4ReturnStatus=0;
    unsigned plrInvalid=0,plrCompleted=0,stationSearch=0;
    struct {
        unsigned tail=0,head=0,doorbells=0,returns=0;
        unsigned read(unsigned reg) const {
            assert(reg==kTclHead+4 || reg==kTxReturnHead);
            return reg==kTclHead+4 ? tail : head;
        }
        void write(unsigned reg,unsigned value) {
            assert((reg==12 || reg==19) && value<256 && !(value&7));
            if(reg==12)++doorbells;else ++returns;
        }
    } bar;
    struct {
        std::array<uint8_t,kTxBuffer+kTxSlotBytes*kTxEntries> mem{};
        uint8_t *bytes(){return mem.data();}
        uint64_t deviceAddress(unsigned pos) const {return 0x1234000000ULL+pos;}
    } dma;
    template<class F> void receiveEthernet(F f) {
        for (auto& p:in) f(p.data(),unsigned(p.size()),0);
        in.clear();
    }
};
#include "join.inc"
static void complete(Current &r,unsigned cookie,unsigned slot) {
    auto *entry=r.dma.bytes()+kTxReturnRing+r.bar.head*4;
    const uint64_t addr=r.dma.deviceAddress(kTxBuffer+slot*kTxSlotBytes);
    putLittle(entry,addr,4);
    putLittle(entry+4,(addr>>32)|(cookie<<12),4);
    putLittle(entry+8,0x234,4);
    r.bar.head=(r.bar.head+8)%256;
}

int main() {
    Current r;
    Original original;
    const uint8_t addr[6]{};
    const Packet a=packet(0x008a,1), b=packet(0x03ca,2), c=packet(0x03ca,3);
    unsigned skipped=0;
    EapolKey first{}, result{};
    r.in={b,a};
    r.sampleReo(addr,addr,first,nullptr,skipped);
    assert(first.length==99 && first.info()==0x008a && skipped==1);
    original.in={a,b};
    original.sampleReo(addr,addr,result);
    assert(result.info()==0x008a && original.in.empty());
    result={};skipped=0;
    r.in={a,b,c};
    r.sampleReo(addr,addr,result,&first,skipped);
    assert(result.length==99 && result.info()==0x03ca && result.bytes[16]==2 && skipped==1);
    auto foreign=b, truncated=b;
    foreign[6]=2;truncated[17]=100;
    r.in={foreign,truncated,packet(0x03ca,1),packet(0x03ca,2,4),a};
    result={};skipped=0;
    r.sampleReo(addr,addr,result,&first,skipped);
    assert(!result.length && skipped==3 && r.in.empty());
    for(unsigned i=0;i<32;i++) {
        r.in.assign(i,a);
        r.in.push_back(b);
        r.in.push_back(c);
        skipped=0; result={};
        r.sampleReo(addr,addr,result,&first,skipped);
        assert(result.length==99 && result.bytes[16]==2 && skipped==i);
        Current q;
        const uint8_t from[6]={2,0,0,0,0,1},to[6]={2,0,0,0,0,2};
        uint8_t payload[kEapolKeyHeader]{};
        memcpy(payload,b.data()+kEtherHeader,sizeof(payload));
        const unsigned bit=1u<<i,other=(i+1)%32;
        q.txHead=i*8;q.bar.tail=(q.txHead+8)%256;
        assert(!q.sendEapol(from,to,payload,false,true));
        assert(!q.txPending && !q.m4Cookie && !q.bar.doorbells);
        q.bar.tail=q.txHead;
        assert(q.plrDataSlot(q.bar.tail)==i);
        // A late completion must never cause overwriting of the old DMA slot.
        q.txPending=bit;
        auto *prior=q.dma.bytes()+kTxBuffer+i*kTxSlotBytes;
        memset(prior,0xa5,kTxSlotBytes);
        const unsigned chosen=q.plrDataSlot(q.bar.tail);
        assert(chosen<32 && chosen!=i);
        assert(q.sendEapol(from,to,payload,false,true));
        assert(q.txHead==other*8 && q.m4Cookie==chosen+1 && q.bar.doorbells==1);
        assert(q.txPending==(bit|(1u<<chosen)));
        for(unsigned j=0;j<kTxSlotBytes;++j)assert(prior[j]==0xa5);
        const auto *frame=q.dma.bytes()+kTxBuffer+chosen*kTxSlotBytes;
        assert(!memcmp(frame,to,6) && !memcmp(frame+6,from,6) && be16(frame+12)==0x888e);
        assert(!memcmp(frame+14,payload,sizeof(payload)));
        assert((le32(q.dma.bytes()+kTclRing+i*32+4)>>12)==chosen+1);
        complete(q,i+1,other); // right cookie, wrong address
        complete(q,0,i);
        assert(q.drainTxReturns()==2 && q.plrInvalid==2 && q.plrPending()==2);
        complete(q,i+1,i);
        assert(q.drainTxReturns()==1 && q.txPending==(1u<<chosen) && q.m4Cookie==chosen+1);
        complete(q,i+1,i);
        complete(q,chosen+1,chosen);
        assert(q.drainTxReturns()==2 && !q.txPending && !q.m4Cookie && q.m4ReturnStatus==0x234);
        assert(q.plrCompleted==2 && q.plrInvalid==3);
        // Full and one-free cannot reserve; a real return must enable retry.
        q.txHead=q.bar.tail=i*8;q.txPending=~0u;
        assert(!q.sendEapol(from,to,payload,true,false));
        complete(q,other+1,other);
        assert(!q.sendEapol(from,to,payload,true,false));
        assert(q.txPending==~(1u<<other) && q.bar.doorbells==1);
        complete(q,i+1,i);
        assert(q.sendEapol(from,to,payload,true,false));
        assert(!q.m4Cookie && q.bar.doorbells==2 && q.txPending==~(1u<<other));
    }
    assert(r.plrDataSlot(256)==32 && r.plrDataSlot(7)==32);
    r.txHead=256;assert(r.plrDataSlot(0)==32);
    r.txHead=1;assert(r.plrDataSlot(0)==32);
    puts("PASS original batch loss reproduced, staged candidate selection, malformed input, 32 TX slots, frame bytes, stale/late returns, WBM headroom and wrap");
}
