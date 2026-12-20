// SPDX-License-Identifier: BSD-2-Clause-Patent
// All MMIO is a dictionary and all DMA is a bounded byte array.
static void indications() {
    Link h{};
    h.dataEndpoint=9;
    h.wmiEndpoint=3;
    const auto record=[&](const CeRxPipe &pipe,unsigned i,unsigned endpoint,unsigned type) {
        auto *frame=h.dma.bytes()+pipe.buffers+i*pipe.stride;
        memset(frame,0,28);
        putLittle(h.dma.bytes()+pipe.statusMemory+i*16,28u<<16,4);
        frame[0]=uint8_t(endpoint);
        frame[2]=20;
        frame[8]=uint8_t(type);
        return frame;
    };
    // The CE1 producer can occupy 31 of 32 slots. A late matching map at
    // its tail must not be lost behind unrelated traffic or an ongoing scan.
    for (unsigned i=0;i<31;++i) record(kCe1,i,9,7);
    record(kCe1,0,3,0x2b)[20]=1;     // wrong endpoint
    record(kCe1,1,9,0x1e)[12]=1;     // wrong peer
    record(kCe1,2,9,0x1e)[9]=1;      // wrong vdev
    record(kCe1,3,9,0x1e)[2]=10;     // truncated map
    auto *map=record(kCe1,30,9,0x2b);
    putLittle(map+20,0x70021,4);
    h.bar.regs[kCe1.registers+0x408]=31*4;
    // Ordinary WMI traffic and a real credit trailer share this poll.
    auto *credit=record(kCe2,0,3,0);
    credit[1]=2;credit[4]=8;credit[20]=1;credit[21]=4;credit[24]=3;credit[25]=2;
    h.bar.regs[kCe2.registers+0x408]=4;
    auto initial=h.stationSearch;
    assert(!h.turn() && h.stationSearch==initial && h.wmiCredits==2);
    assert(!h.turn(true) && h.stationSearch==initial);
#ifndef R65_CONTROL
    assert(h.httRx.index==11 && h.httRx.held && h.controlRx.index==1 && !h.controlRx.held);
#endif
    for(unsigned i=0;i<8;++i) assert(!h.turn());
    printf("linked CE1 returned=%u/31 late peer updated=%u WMI credits=%u\n",
           h.httRx.index,unsigned(h.stationSearch!=initial),h.wmiCredits);
#ifdef R65_CONTROL
    assert(h.httRx.index==0 && h.stationSearch==initial && h.wmiCredits==2);
#else
    assert(h.httRx.index==31 && !h.httRx.held && h.stationSearch==0x700021);
    assert(h.bar.read(kCe1.shadow+4)==124 && h.bar.read(kCe1.shadow)==60);
    assert(testAst==h.stationSearch && (testHttEvents&(1u<<7)));
    record(kCe1,31,9,0x1e)[2]=100; // invalid length, release just this one
    map=record(kCe1,0,9,0x1e);
    putLittle(map+18,0x112,2);
    putLittle(map+20,2,4);
    h.bar.regs[kCe1.registers+0x408]=4;
    assert(!h.turn() && h.httRx.index==0 && h.httRx.dropped==1);
    assert(!h.turn() && h.httRx.index==1 && h.stationSearch==0x200112 && !h.httRx.consecutive);
    h.bar.regs[kCe1.registers+0x408]=128;
    assert(h.turn()==EPROTO); // preserve hard CE error
    assert(h.wmiCredits==2);
#endif
}
static void switchPeer() {
    Link h{};
    h.dataEndpoint=9;
    uint8_t first[6]{2,0,0,0,0,1}, second[6]{2,0,0,0,0,2};
    const auto enqueue=[&](unsigned i,const uint8_t *ap,unsigned info) {
        auto *p=h.dma.bytes()+kCe1.buffers+i*kCe1.stride;
        putLittle(h.dma.bytes()+kCe1.statusMemory+i*16,28u<<16,4);
        p[0]=9; p[2]=20; p[8]=0x2b;
        memcpy(p+12,ap,6);
        putLittle(p+20,info,4);
        h.bar.regs[kCe1.registers+0x408]=(i+1)*4;
    };
    const auto initial=h.stationSearch;
    assert(!slept);
    enqueue(0,first,0x70021);
    const auto poll=[]{};
    assert(!h.readPeerMap(first,poll) && h.stationSearch==0x700021 && testPeerMap);
    slept=0;
    h.txPending=1u<<5;
    h.plrLayout.pending=4;
    enqueue(1,first,0x70040);
    h.dma.bytes()[kCe1.buffers+kCe1.stride+2]=100; // malformed preceding entry
    enqueue(2,second,0x70041); // even a matching entry predating creation is stale
    memcpy(bss.bssid,second,6);
#ifndef R65_CONTROL
    assert(!h.plrBeginPeer(poll) && !testPeerMap && !testAst);
    assert(h.httRx.index==3 && h.httRx.dropped==1);
#endif
    uint8_t frame[42]{};
    h.sendEthernet(frame,sizeof(frame),false);
    const auto route=le32(h.dma.bytes()+kTclRing+24);
    printf("A to B before first B map, stale AST used=%u first TX head=%u\n",
           unsigned(route!=initial),h.txHead);
    assert(h.txHead==8 && h.txPending==33 && h.plrLayout.pending==4 && !slept);
#ifdef R65_CONTROL
    assert(route==0x700021);
#else
    assert(route==initial);
    enqueue(3,first,0x50034);
    assert(!h.turn() && h.stationSearch==initial && !testPeerMap);
    enqueue(4,second,0x60067);
    assert(!h.turn() && h.stationSearch==0x600067 && testPeerMap && !slept);
    h.sendEthernet(frame,sizeof(frame),false);
    assert(le32(h.dma.bytes()+kTclRing+32+24)==0x600067 && h.txPending==35);
    // Same BSSID retry, no further indication. Use cold-start behavior.
    enqueue(5,second,0x70089);
    assert(!h.plrBeginPeer(poll) && !testPeerMap && !testAst);
    assert(!h.turn() && h.stationSearch==initial && !slept);
    h.sendEthernet(frame,sizeof(frame),false);
    assert(le32(h.dma.bytes()+kTclRing+64+24)==initial && h.txPending==39);
    h.bar.regs[kCe1.registers+0x408]=3;
    assert(h.plrBeginPeer(poll)==EPROTO && h.txPending==39 && !slept);
    puts("PASS stale maps, missing map, later current map, old DMA and REO lifetime, malformed CE abort");
#endif
}
static void control() {
    // Opaque payload for the TX slot allocator only. No station/key exchange.
    uint8_t bytes[8]{};
    const auto submit=[&](Link &h) {
#ifdef R65_CONTROL
        if (!h.plrJoinTxReady()) return false;
        h.sendEapol(mac,bss.bssid,bytes,false,true);
        return true;
#else
        return h.sendEapol(mac,bss.bssid,bytes,false,true);
#endif
    };
    Link busy{},full{};
    busy.txPending=1;
    auto *old=busy.dma.bytes()+kTxBuffer;
    memset(old,0x51,kTxSlotBytes);
    const bool relocated=submit(busy);
    for(unsigned i=0;i<kTxSlotBytes;++i) assert(old[i]==0x51);
    full.txPending=0xfffffffe;
    const bool over=submit(full);
    printf("join free slot used=%u 32nd DMA allowed=%u\n",unsigned(relocated),unsigned(over));
#ifdef R65_CONTROL
    assert(!relocated && over && full.txPending==0xffffffff);
#else
    assert(relocated && !over && full.txPending==0xfffffffe && !full.m4Cookie && !full.txHead);
    assert(busy.m4Cookie==2 && busy.txHead==8 && busy.txPending==3);
    auto *entry=busy.dma.bytes()+kTclRing;
    assert((le32(entry+4)>>12)==2);
    memcpy(busy.dma.bytes()+kTxReturnRing,entry,32);
    busy.bar.regs[kTxReturnHead]=8;
    assert(busy.drainTxReturns()==1 && busy.txPending==1 && !busy.m4Cookie);
    busy.bar.regs[kTclHead+4]=1;
    assert(!submit(busy));
    busy.bar.regs[kTclHead+4]=16;
    assert(!submit(busy)); // TCL itself full
#endif
}
static void receiveTiming() {
    HtcProbe h{};
    h.reoRingCount=1;
    const auto &r=kReoDestinations[0];
    unsigned head=0,seen=0;
    const auto queue=[&](unsigned slot,unsigned len) {
        const auto off=h.dataOffset(slot);
        auto *d=h.dma.bytes()+r.ring+(head++)*32;
        putLittle(d,h.dma.deviceAddress(off),8);
        putLittle(d+4,1|(slot<<12),4);
        putLittle(d+16,len<<3,4);
        auto *packet=h.dma.bytes()+off;
        packet[120]=uint8_t(slot);
        h.bar.regs[r.head]=8*head;
        return packet;
    };
    const auto drain=[&] {
        assert(!h.plrDrainRx([&](const uint8_t *p,unsigned n,bool err) {
            assert(!err && (n==42 || n==1514));
            ++seen;
            ace6t_wifi_net_input_enqueue(p,n);
        },mac,false));
        ace6t_wifi_net_input_flush();
    };
    // An ARP-sized reply becomes ready at the second cache invalidation.
    late=queue(0,42); readyAt=2; invalidations=0;
    drain();
    const auto timely=delivered;
    late=nullptr;
    auto *next=queue(0,42); // reused slot, no new DONE yet
    queue(35,1514)[63]=128; // independent full-MTU completion
    drain();
    printf("delayed input through ifnet=%u posted slots while next incomplete=%u total delivered=%u\n",
           timely,h.refillHeads[0]/2,seen);
#ifdef R65_CONTROL
    // The second invalidation occurred in postData, so the old bit now authorizes the next incomplete packet.
    assert(timely==0 && seen==2 && h.refillHeads[0]==6 && next[63]==128);
    (void)next;
#else
    assert(timely==1 && seen==2 && delivered==2 && h.refillHeads[0]==4);
    assert(h.plrHeld(0) && !h.plrHeld(35));
    ++activeGeneration;
    drain();
    assert(h.plrHeld(0) && h.refillHeads[0]==4);
    next[63]=128;
    drain();
    assert(!h.plrHeld(0) && !next[63] && h.refillHeads[0]==6 && seen==2);
    // A duplicate descriptor must not release or dispatch a held slot twice.
    auto *last=queue(127,1514); drain(); assert(h.plrHeld(127));
    queue(127,1514)[63]=128; drain();
    assert(!h.plrHeld(127) && !last[63] && h.refillHeads[1]==2 && seen==2);
    queue(127,1514)[63]=128; drain();
    assert(seen==3 && h.refillHeads[1]==4 && delivered==3);
    auto *bad=queue(126,1514);
    bad[63]=128; bad[59]=0x80;
    drain(); assert(seen==3 && delivered==3 && !allocations);
    puts("PASS held DMA, generation change, duplicate, later slot reuse, reject and mbuf release");
#endif
}
// Check that Ethernet data and software checksums survive both the real
// TCL writer and a fresh REO -> mbuf path. Only the two ends are fixtures.
static void ethernet() {
    Worker w{};
    auto &h=w.htc;
    h.reoRingCount=1;
    const uint8_t sender[]={2,0,0,0,0,1};
    const uint8_t target[]={2,0,0,0,0,2};
    const uint8_t source4[]={192,0,2,1},dest4[]={192,0,2,2};
    const auto frame=[&](const uint8_t *dst,unsigned type,unsigned n) {
        Bytes b(n);
        memcpy(b.data(),dst,6);
        memcpy(b.data()+6,sender,6);
        putNetwork16(b.data()+12,type);
        return b;
    };
    const uint8_t broad[]={255,255,255,255,255,255};
    Bytes arp=frame(broad,0x0806,42);
    auto *a=arp.data()+14;
    putNetwork16(a,1); putNetwork16(a+2,0x0800); a[4]=6; a[5]=4;
    putNetwork16(a+6,1); memcpy(a+8,sender,6); memcpy(a+14,source4,4); memcpy(a+24,dest4,4);
    Bytes ip=frame(target,0x0800,1514);
    auto *v=ip.data()+14;
    v[0]=0x45; putNetwork16(v+2,1500); v[8]=64; v[9]=17;
    memcpy(v+12,source4,4); memcpy(v+16,dest4,4);
    putNetwork16(v+10,ipChecksum(v,20));
    auto *udp=v+20;
    putNetwork16(udp,4000); putNetwork16(udp+2,4001); putNetwork16(udp+4,1480);
    for(unsigned k=8;k<1480;++k)udp[k]=uint8_t(k);
    Bytes pseudo4(12+1480);
    memcpy(pseudo4.data(),v+12,8); pseudo4[9]=17; putNetwork16(pseudo4.data()+10,1480);
    memcpy(pseudo4.data()+12,udp,1480);
    putNetwork16(udp+6,ipChecksum(pseudo4.data(),pseudo4.size()));
    memcpy(pseudo4.data()+12,udp,1480);
    assert(!ipChecksum(v,20) && !ipChecksum(pseudo4.data(),pseudo4.size()));
    // IPv6 solicited-node multicast and an ICMPv6 Neighbor Solicitation.
    const uint8_t multicast[]={0x33,0x33,0xff,0,0,2};
    Bytes nd=frame(multicast,0x86dd,14+40+32);
    auto *ip6=nd.data()+14;
    ip6[0]=0x60; putNetwork16(ip6+4,32); ip6[6]=58; ip6[7]=255;
    ip6[8]=0xfe; ip6[9]=0x80; ip6[23]=1;
    ip6[24]=0xff; ip6[25]=2; ip6[35]=1; ip6[36]=0xff; ip6[39]=2;
    auto *icmp=ip6+40;
    icmp[0]=135; icmp[8]=0xfe; icmp[9]=0x80; icmp[23]=2;
    icmp[24]=1; icmp[25]=1; memcpy(icmp+26,sender,6);
    Bytes pseudo6(40+32);
    memcpy(pseudo6.data(),ip6+8,32); pseudo6[35]=32; pseudo6[39]=58;
    memcpy(pseudo6.data()+40,icmp,32);
    putNetwork16(icmp+2,ipChecksum(pseudo6.data(),pseudo6.size()));
    memcpy(pseudo6.data()+40,icmp,32);
    assert(!ipChecksum(pseudo6.data(),pseudo6.size()));
    const std::vector<Bytes> want{arp,ip,nd};
    outgoing=want; incoming.clear();
    assert(w.poll() && !w.result && outgoing.empty() && h.txPending==7);
    for(unsigned i=0;i<want.size();++i) {
        auto *dst=h.dma.bytes()+kTxBuffer+i*kTxSlotBytes;
        assert(!memcmp(dst,want[i].data(),want[i].size()));
        assert(le32(h.dma.bytes()+kTclRing+i*32+16)==want[i].size());
    }
    bss.capability=0x10;
    memcpy(bss.bssid,target,6);
    const auto &r=kReoDestinations[0];
    for(unsigned i=0;i<6;++i) {
        const auto &input=want[i%3];
        unsigned off=h.dataOffset(i),pad=i%4;
        auto *d=h.dma.bytes()+r.ring+i*32;
        putLittle(d,h.dma.deviceAddress(off),8);
        putLittle(d+4,1u|(i<<12),4);
        putLittle(d+16,input.size()<<3,4);
        auto *buf=h.dma.bytes()+off;
        putLittle(buf+16,pad<<26,4);
        putLittle(buf+0x2c,2u<<8,4);
        putLittle(buf+0x3c,(1u<<31)|(i==3?1u<<10:0u),4);
        putLittle(buf+0x50,9,4);
        putLittle(buf+0x60,i==4?0u:0x4000u,2);
        memcpy(buf+0x6a,i==5?sender:target,6);
        memcpy(buf+120+pad,input.data(),input.size());
    }
    const auto rejected=nativeRxRejected;
    h.bar.regs[r.head]=48;
    assert(w.poll() && !w.result);
    assert(incoming==want && nativeRxRejected-rejected==3 && !misaligned && !allocations);
    puts("PASS exact ARP broadcast, IPv4 full-MTU UDP, IPv6 multicast ND and software checksums; three invalid RX rejected");
}
#ifndef R65_CONTROL
#include "net-bulk.inc"
#endif
int main() {
    indications();
    switchPeer();
    control();
    receiveTiming();
    ethernet();
#ifndef R65_CONTROL
    stress();
#endif
}
