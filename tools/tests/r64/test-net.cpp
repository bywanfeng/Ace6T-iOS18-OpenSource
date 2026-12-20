// SPDX-License-Identifier: BSD-2-Clause-Patent
// RX/TX byte arrays and clock inputs only. No sockets or live DMA.
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cerrno>
#include <vector>
#include <map>

#ifdef ONLY_FLOW
struct DhcpTrace { uint32_t xid{},offered{},seen{},router{},mask{}; };
uint16_t be16(const uint8_t *p){return uint16_t((p[0]<<8)|p[1]);}
uint32_t le32(const uint8_t *p){uint32_t v;memcpy(&v,p,4);return v;}
void putNetwork16(uint8_t *p,unsigned n){p[0]=n>>8;p[1]=n;}
#else
using Bytes = std::vector<uint8_t>;
struct Dma {
    Bytes ram = Bytes(0x172000);
    uint8_t *bytes(){return ram.data();}
    uint64_t deviceAddress(unsigned at){assert(at<ram.size());return 0x123000000ULL+at;}
    unsigned faultStatus(){return 0;}
};
struct Bar {
    std::map<unsigned,unsigned> regs;
    unsigned read(unsigned i) const {return regs.count(i)?regs.at(i):0;}
    void write(unsigned i,unsigned val){regs[i]=val;}
};
void invalidateWlanReceive(const uint8_t*,unsigned){}
void cleanWlanDma(const uint8_t*,unsigned){}
void PE_parse_boot_argn(const char*,unsigned*,size_t){}
uint64_t mach_absolute_time(){return 1000000;}
void absolutetime_to_nanoseconds(uint64_t t,uint64_t *n){*n=t;}
#define IOLog(...) ((void)0)
uint32_t nativeOffer,nativeAck,nativeDhcpSeen,nativeTx,nativeRx,refillTail,refillReturned;
uint32_t macRefillTail,macErrorHead,refillError,wlanDmaFault,refillReturnHead,m4ReturnStatus;
uint32_t nativeRxSeen,nativeRxRejected,nativeRxRejectMask;
unsigned activeGeneration=1;
bool cancelled=false,commitAllowed=true;
bool ace6t_wifi_net_cancelled(uint32_t){return cancelled;}
bool ace6t_wifi_net_commit_tx(uint32_t gen,unsigned,void(*publish)(void*),void* ctx){
    if (!commitAllowed || cancelled || gen!=activeGeneration)return false;
    publish(ctx);return true;
}
unsigned waiting;
uint8_t mac[6]{},nativePacket[1514]{};
struct {uint8_t bssid[6]{};unsigned capability{};} bss;
unsigned ace6t_wifi_net_next_tx(uint8_t *p,unsigned limit){
    if (!waiting) return 0;
    --waiting;
    const unsigned n=waiting%2?1514:42;
    assert(n<=limit);
    memset(p,0,n);
    p[12]=8;p[13]=n==42?6:0;
    p[20]=uint8_t(waiting);
    return n;
}
constexpr int MBUF_DONTWAIT=0, DLT_EN10MB=1;
constexpr unsigned kEtherFrameMax=1514, ETHER_HDR_LEN=14;
struct Packet {
    Bytes bytes;
    uint8_t *data{},*header{};
    size_t n{},total{};
    Packet *next{};
};
using mbuf_t=Packet*;
unsigned plrRxError,allocations,limit=512,delivered,misaligned,largest;
int interface=1;
bool linked=true,cutLink=false;
struct ifnet_stat_increment_param{unsigned packets_in{};uint64_t bytes_in{};};
int mbuf_allocpacket(int,size_t n,unsigned *segments,mbuf_t *out){
    assert(*segments==1);
    if(allocations>=limit){*segments=2; return ENOMEM;}
    ++allocations;auto *p=new Packet{};
    p->bytes.resize(n); p->data=p->bytes.data(); *out=p; return 0;
}
uint8_t *mbuf_data(mbuf_t p){return p->data;}
int mbuf_setdata(mbuf_t p,uint8_t *start,size_t n){
    assert(start+n==p->bytes.data()+p->bytes.size());
    p->data=start;p->n=n;return 0;
}
void mbuf_pkthdr_setlen(mbuf_t p,size_t n){p->total=n;}
void mbuf_pkthdr_setrcvif(mbuf_t,int){}
void mbuf_pkthdr_setheader(mbuf_t p,uint8_t *h){p->header=h;}
void mbuf_setnextpkt(mbuf_t p,mbuf_t next){p->next=next;}
mbuf_t mbuf_nextpkt(mbuf_t p){return p->next;}
void mbuf_freem(mbuf_t p){assert(allocations);--allocations;delete p;}
void bpf_tap_in(int,int,mbuf_t p,uint8_t *h,unsigned n){assert(h+n==p->data);}
int ifnet_input(int,mbuf_t head,ifnet_stat_increment_param *s){
    unsigned count=0,total=0;
    while(head){
        auto *p=head;head=head->next;
        assert(p->header+14==p->data&&p->n==p->total);
        if (uintptr_t(p->data)%4)++misaligned;
        ++count;++delivered;total+=unsigned(p->n+14);
        mbuf_freem(p);
    }
    assert(count==s->packets_in&&total==s->bytes_in);
    if(count>largest)largest=count;
    if(cutLink)linked=false;
    return 0;
}
void ace6t_wifi_net_input_flush();
#endif
#include "actual-net.inc"
#ifndef ONLY_FLOW
static void tx(){
    Worker w{};
    auto &h=w.htc;
    // Simulate 32 submissions, reaping 31, leaving slot 0 owned by WBM.
    h.txPending=1;waiting=40;
    auto *old=h.dma.bytes()+kTxBuffer;
    memset(old,0xaa,kTxSlotBytes);
    const auto before=nativeTx;
    w.poll();
    for (unsigned i=0;i<kTxSlotBytes;++i) assert(old[i]==0xaa);
    printf("TCL wrap, one delayed DMA buffer: %u new submissions\n",nativeTx-before);
#ifdef R63
    assert(nativeTx==before && waiting==40 && !h.txHead);
#else
    assert(nativeTx-before==30 && waiting==10 && h.plrPending()==31 && w.moved==30);
    assert(h.bar.read(ceShadow(12))==240);
    // The descriptor order stays FIFO. Returns can arrive in any order.
    for(unsigned i=0;i<30;++i){
        auto *e=h.dma.bytes()+kTclRing+i*32;
        uint32_t cookie=le32(e+4)>>12;
        assert(cookie==i+2);
        auto offset=kTxBuffer+(cookie-1)*kTxSlotBytes;
        auto addr=le32(e)|(uint64_t(le32(e+4)&255)<<32);
        assert(addr==h.dma.deviceAddress(offset)&&h.dma.bytes()[offset+20]==39-i);
        assert(le32(e+16)==(i%2?42u:1514u));
        memcpy(h.dma.bytes()+kTxReturnRing+(29-i)*32,e,32);
    }
    h.bar.regs[kTclHead+4]=240;
    assert(h.plrDataSlot(240)==32);
    h.bar.regs[kTxReturnHead]=240;
    assert(h.drainTxReturns()==30&&h.txPending==1&&h.plrCompleted==30);
    // Bad address, bad cookie and a duplicate return cannot free slot 0.
    for(unsigned i=0;i<3;++i){
        auto *p=h.dma.bytes()+kTxReturnRing+((30+i)%32)*32;
        putLittle(p,h.dma.deviceAddress(kTxBuffer+(i?0:kTxSlotBytes)),8);
        putLittle(p+4,1u | ((i==1?33u:1u)<<12),4);
    }
    h.bar.regs[kTxReturnHead]=0;
    assert(h.drainTxReturns()==2&&h.txPending==1&&h.plrInvalid==2);
    h.bar.regs[kTxReturnHead]=8;
    assert(h.drainTxReturns()==1&&!h.txPending);
    memcpy(h.dma.bytes()+kTxReturnRing+32,h.dma.bytes()+kTxReturnRing,32);
    h.bar.regs[kTxReturnHead]=16;
    assert(h.drainTxReturns()==1&&!h.txPending&&h.plrInvalid==3);
    commitAllowed=false;
    assert(!w.poll()&&!h.txPending&&h.txHead==240&&h.bar.read(ceShadow(12))==240);
    assert(nativeTx-before==30);
    commitAllowed=true;
    for(unsigned i=0;i<32;++i){
        h.txPending=1u<<i;h.txHead=i*8;
        assert(h.plrDataSlot(h.txHead)<32 && h.plrDataSlot(h.txHead)!=i);
        assert(h.plrDataSlot((h.txHead+8)%256)==32);
        assert(h.plrDataSlot(256)==32 && h.plrDataSlot(9)==32);
        h.txPending=~h.txPending;
        assert(h.plrDataSlot(h.txHead)==32);
    }
    h.txHead=256;assert(h.plrDataSlot(0)==32);
#endif
    waiting=0;
}

static void rx(){
    Worker w{}; auto &h=w.htc;h.reoRingCount=3;
    auto desc=[&](unsigned ring,unsigned k,unsigned id,unsigned len){
        auto *p=h.dma.bytes()+ring+k*32;
        unsigned offset=h.dataOffset(id);
        putLittle(p,h.dma.deviceAddress(offset),8);
        putLittle(p+4,1u|(id<<12),4);
        putLittle(p+16,len<<3,4);
        putLittle(h.dma.bytes()+offset+60,1u<<31,4);
        h.dma.bytes()[offset+132]=8;
    };
    auto poll=[&](unsigned ring,unsigned n){
        h.bar.regs[kReoDestinations[ring].head]=n*8;
    };
    desc(kReoDataRing,0,0,42);desc(kReoDataRing,1,0,42);
    desc(kReoDataRing,2,127,1514);desc(kReoFallbackRing,0,127,1514);
    poll(0,3);poll(2,1);
    w.poll();
    printf("REO 2 unique + 2 duplicate completions: submitted=%u reposted=%u\n",
           delivered,(h.refillHeads[0]+h.refillHeads[1])/2);
#ifdef R63
    assert(delivered==4&&h.refillHeads[0]==4&&h.refillHeads[1]==4);
#else
    assert(delivered==2&&h.refillHeads[0]==2&&h.refillHeads[1]==2&&h.plrDuplicate==2);
    desc(kReoDataRing,3,0,42);poll(0,4);w.poll();
    assert(delivered==3&&h.refillHeads[0]==4);
    // Return the same DMA slot in two entries of one WBM batch.
    h.dataEnabled=true;
    desc(kReturnRing,0,4,42);desc(kReturnRing,1,4,42);
    h.bar.regs[kWbmReturnHead]=16;
    assert(!h.serviceData() && h.refillHeads[0]==6 && h.plrDuplicate==3);
    assert(h.bar.read(ceShadow(20))==16);
    h.bar.regs[kWbmReturnHead]=17;assert(h.serviceData()==EPROTO);
    // A CE poll arriving first has no Ethernet callback. It must leave
    // overlapping returns for the combined REO + WBM batch.
    const unsigned savedDelivered=delivered,savedReturned=refillReturned;
    desc(kReoDataRing,4,0,42);desc(kReoFallbackRing,1,127,1514);
    poll(0,5);poll(2,2);
    desc(kReturnRing,2,0,42);desc(kReturnRing,3,127,1514);desc(kReturnRing,4,66,42);
    h.bar.regs[kWbmReturnHead]=40;
    assert(!h.serviceData() && h.returnTail==16 && h.refillHeads[0]==6 && h.refillHeads[1]==2);
    assert(w.poll() && !w.result && delivered==savedDelivered+2);
    assert(h.returnTail==40 && h.reoTails[0]==40 && h.reoTails[2]==16);
    assert(h.refillHeads[0]==8 && h.refillHeads[1]==6 && h.plrDuplicate==5);
    assert(refillReturned==savedReturned+1 && h.bar.read(ceShadow(20))==40);
    assert(le32(h.dma.bytes()+kRefillPointers)==8 && le32(h.dma.bytes()+kMacPointers)==6);
    // Valid before and after a bad WBM descriptor. No partial cursor,
    // publication, counters or packet delivery, even after repeated polls.
    desc(kReoDataRing,5,127,42);poll(0,6);
    desc(kReturnRing,5,9,42);desc(kReturnRing,6,10,42);desc(kReturnRing,7,11,42);
    h.bar.regs[kWbmReturnHead]=64;
    auto *bad=h.dma.bytes()+kReturnRing+6*32;
    const auto savedData=h.dma.ram;
    const auto savedRegs=h.bar.regs;
    const auto savedReo=h.reoPackets[0],savedSeen=nativeRxSeen;
    auto unchanged=[&]{
        assert(h.returnTail==40 && h.reoTails[0]==40 && h.reoPackets[0]==savedReo);
        assert(h.refillHeads[0]==8 && h.refillHeads[1]==6 && h.plrDuplicate==5);
        assert(refillReturned==savedReturned+1 && delivered==savedDelivered+2 && nativeRxSeen==savedSeen);
        assert(!allocations);
    };
    for (unsigned fault=0;fault<3;++fault) {
        if (!fault) putLittle(bad+4,1u|(128u<<12),4);
        else if (fault==1) bad[0]^=1;
        else putLittle(bad+8,0x40,4);
        const auto frozen=h.dma.ram;
        for (unsigned repeat=0;repeat<3;++repeat) {
            assert(h.serviceData()==EPROTO);
            w.result=0;refillError=0;
            assert(!w.poll() && w.result==EPROTO && refillError==EPROTO);
            unchanged();
            assert(h.bar.regs==savedRegs && h.dma.ram==frozen);
        }
        memcpy(bad,savedData.data()+kReturnRing+6*32,32);
    }
    // A latched failure survives another scan callback until the outer owner
    // handles it. A fresh attempt can consume the original complete batch.
    assert(!w.poll() && w.result==EPROTO);unchanged();
    for(unsigned fault=0;fault<3;++fault){
        if (!fault) h.bar.regs[kReoDestinations[2].head]=9;
        else if (fault==1) h.dma.bytes()[kReoDataRing+5*32]^=1;
        else h.returnTail=9;
        w.result=0;assert(!w.poll() && w.result==EPROTO);
        poll(2,2);h.returnTail=40;
        if (fault==1) h.dma.bytes()[kReoDataRing+5*32]^=1;
        unchanged();
        assert(h.bar.regs==savedRegs && h.dma.ram==savedData);
    }
    w.result=0;assert(w.poll() && !w.result && delivered==savedDelivered+3);
    assert(h.returnTail==64 && h.reoTails[0]==48 && h.refillHeads[0]==14 && h.refillHeads[1]==8);
    assert(!w.poll() && refillReturned==savedReturned+4 && delivered==savedDelivered+3);
    // Wrap both rings. All 128 buffers appear in WBM. The first and last
    // also appear in REO, and each remaining WBM entry repeats one cookie.
    h.returnTail=(kReturnEntries-1)*8;h.reoTails[0]=(kReoEntries-1)*8;
    desc(kReoDataRing,kReoEntries-1,0,42);desc(kReoDataRing,0,127,42);poll(0,1);
    for(unsigned k=0;k<kReturnEntries-1;++k)
        desc(kReturnRing,(k+kReturnEntries-1)%kReturnEntries,k%kDataCount,42);
    h.bar.regs[kWbmReturnHead]=(kReturnEntries-2)*8;
    assert(w.poll() && !w.result && delivered==savedDelivered+5);
    assert(h.returnTail==(kReturnEntries-2)*8 && h.reoTails[0]==8);
    assert(h.refillHeads[0]==14+128 && h.refillHeads[1]==8+128);
    assert(h.plrDuplicate==5+kReturnEntries-1+2-kDataCount);
    assert(refillReturned==savedReturned+4+126);
    puts("PASS REO+WBM combined, CE deferral, malformed rollback, retry and 1023 return wrap");
#endif
    uint8_t frame[1514]{};
    auto before=delivered;
    limit=1;
    ace6t_wifi_net_input_enqueue(frame,42);ace6t_wifi_net_input_enqueue(frame,1514);
    ace6t_wifi_net_input_flush();
    printf("1-buffer pressure, ARP + MTU frame: delivered=%u errors=%u unaligned=%u\n",
           delivered-before,plrRxError,misaligned);
    assert(!allocations);
#ifdef R63
    assert(delivered-before==1&&plrRxError==1&&misaligned);
#else
    assert(delivered-before==2&&!plrRxError&&!misaligned&&ace6t_wifi_net_rx_retry()==1);
    cutLink=true;
    ace6t_wifi_net_input_enqueue(frame,42);ace6t_wifi_net_input_enqueue(frame,1514);
    assert(!linked&&!allocations&&ace6t_wifi_net_rx_retry()==1);
    cutLink=false;linked=true;limit=512;
    for(unsigned i=0;i<129;i++)ace6t_wifi_net_input_enqueue(frame,1514);
    ace6t_wifi_net_input_flush();
    assert(!allocations&&largest==64);
#endif
}
#endif

static void flow(){
    PlrPath p{};
    DhcpTrace d{};
    d.seen=15;d.offered=10;d.xid=1;d.mask=0xffffff;
    uint8_t frame[128]{};
    auto *ip=frame+14,*t=ip+20;
    auto setup=[&](bool send,unsigned proto,unsigned size,unsigned port){
        memset(frame,0,sizeof(frame));frame[12]=8;
        ip[0]=0x45;ip[9]=proto;ip[12]=send?10:12;ip[16]=send?12:10;
        putNetwork16(ip+2,20+size);
        putNetwork16(t,send?42000:port);putNetwork16(t+2,send?port:42000);
    };
    auto dns=[&](bool send,unsigned id,uint32_t ms,unsigned type=0){
        // One query for the root and one A answer. A short capture cannot
        // drive a transition based on bytes beyond the IPv4 or UDP extent.
        const unsigned n=send?25:41;
        setup(send,17,n,53);
        putNetwork16(t+4,n);putNetwork16(t+8,id);
        t[10]=send?1:(type==1?130:128);t[11]=type==2?3:0;
        putNetwork16(t+12,1);putNetwork16(t+14,send?0:1);
        t[22]=t[24]=1;t[25]=0xc0;t[26]=12;t[28]=t[30]=1;t[36]=4;
        if(type==3)putNetwork16(t+4,n+1);
        if(type==4)ip[6]=32;
#ifdef R63
        (void)ms; p.count(frame,34+n,d,send);
#else
        p.count(frame,34+n,d,send,ms);
#endif
    };
    dns(true,1,0);dns(true,2,1);dns(false,1,2);dns(false,2,3);
    printf("2 concurrent DNS queries: %u matched replies\n",p.dnsReply);
#ifdef R63
    assert(p.dnsReply==1);
#else
    assert(p.dnsReply==2 && p.dnsOk==2);
    dns(false,2,4);dns(true,3,5);dns(false,3,6,3);dns(false,3,7,4);
    assert(p.dnsReply==2);
    dns(false,3,8,1);dns(true,4,9);dns(false,4,10,2);
    assert(p.dnsReply==4 && p.dnsTrunc==1 && p.dnsError==1 && p.dnsOk==2);
    dns(true,5,11);++d.xid;dns(false,5,12);
    dns(true,6,13);dns(false,6,15014);
    assert(p.dnsReply==4);
    dns(true,7,0xfffffffc);dns(false,7,21);
    assert(p.dnsReply==5);
    for(unsigned i=0;i<17;++i)dns(true,10+i,22+i);
    assert(p.evicted==1);
    dns(false,10,40);assert(p.dnsReply==5);
    dns(false,11,41);assert(p.dnsReply==6);
    auto tcp=[&](bool send,unsigned flags,uint32_t seq,uint32_t ack,uint32_t ms,unsigned payload=0,
                 unsigned kind=0){
        setup(send,6,20+payload,443);
        putNetwork16(t+4,seq>>16);putNetwork16(t+6,seq);
        putNetwork16(t+8,ack>>16);putNetwork16(t+10,ack);
        t[12]=80;t[13]=flags;
        if(kind==1)ip[6]=32;
        if(kind==2)ip[send?16:12]=10;
        if(kind==3)t[12]=0xf0;
        p.count(frame,54+payload,d,send,ms);
    };
    for(unsigned i=1;i<4;++i)tcp(true,2,100,0,48,0,i);
    assert(!p.syn);
    tcp(true,2,100,0,50);tcp(true,2,100,0,51);
    tcp(false,18,200,102,52);
    assert(p.syn==1&&!p.synack);
    tcp(false,18,200,101,53);tcp(false,18,200,101,54);
    tcp(false,24,201,102,55,2);
    assert(p.synack==1&&!p.bidir);
    tcp(true,24,101,201,56,1);
    tcp(false,24,201,101,57,2);tcp(false,24,201,103,57,2);
    assert(!p.bidir);
    tcp(false,24,201,102,58,1);tcp(false,24,201,102,59,1);
    assert(p.port443==1 && p.bidir==1);
    tcp(true,2,100,0,60);tcp(false,18,200,101,30061);
    tcp(true,2,100,0,30062);++d.xid;tcp(false,18,200,101,30063);
    assert(p.synack==1);
    tcp(true,2,0xfffffffd,0,30064);
    tcp(false,18,1000,0xfffffffe,30065);
    tcp(true,24,0xfffffffe,1001,30066,4);
    tcp(true,24,2,1001,30067,2);
    tcp(false,24,1001,4,30068,1);
    assert(p.bidir==2 && p.port443==2);
    puts("PASS flow bounds, expiry, lease change, wrap, duplicate, fragments, bidirectional TCP");
#endif
}
int main(){
#ifndef ONLY_FLOW
    tx();rx();
#endif
    flow();
}
