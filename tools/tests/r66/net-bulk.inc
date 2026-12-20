// SPDX-License-Identifier: BSD-2-Clause-Patent
// Offline frames using documentation-only addresses. No network.
static Bytes payload(unsigned src,unsigned dst,unsigned proto,unsigned n,unsigned message=0){
    assert(n>=54 && n<=1514);
    if (proto!=6) assert(n>=(message?311u:(src<1024?82u:66u)));
    Bytes frame(n);
    frame[0]=2;frame[6]=2;frame[11]=1;
    putNetwork16(frame.data()+12,0x0800);
    auto *ip=frame.data()+14;
    ip[0]=0x45;ip[8]=64;ip[9]=proto;putNetwork16(ip+2,n-14);
    auto *port=ip+20;
    putNetwork16(port,src);putNetwork16(port+2,dst);
    bool rx=src<1024 && src!=68;
    const uint8_t here[]={192,0,2,5},other[]={198,51,100,2},gateway[]={192,0,2,1};
    memcpy(ip+12,rx?other:here,4);memcpy(ip+16,rx?here:other,4);
    if(proto==6){port[12]=0x50;port[13]=0x18;for(unsigned i=20;i<n-34;i++)port[i]=uint8_t(i);}
    else{
       putNetwork16(port+4,n-34);
       auto *app=port+8;
       if(message){
         app[0]=rx?2:1;app[1]=1;app[2]=6;
         putLittle(app+4,0x1234,4);
         if(rx)memcpy(app+16,here,4);
         memcpy(app+28,mac,6);
         putLittle(app+236,0x63538263,4);
         unsigned off=240;
         auto opt=[&](unsigned t,const uint8_t* a){app[off++]=t;app[off++]=4;memcpy(app+off,a,4);off+=4;};
         app[off++]=53;app[off++]=1;app[off++]=message;
         if(message!=1)opt(54,gateway);
         if(message==3)opt(50,here);
         if(message==5){const uint8_t m[]={255,255,255,0};opt(1,m);opt(3,gateway);opt(6,other);}
         app[off]=255;
       } else {
         const uint8_t lookup[]={0x22,0x11,1,0,0,1,0,0,0,0,0,0,1,'x',4,'t','e','s','t',0,0,1,0,1};
         memcpy(app,lookup,sizeof(lookup));
         if(rx){app[2]=0x81;app[3]=0x80; app[7]=1;
           const uint8_t rr[]={0xc0,12,0,1,0,1,0,0,0,10,0,4,192,0,2,19};memcpy(app+sizeof(lookup),rr,sizeof(rr));}
       }
    }
    putNetwork16(ip+10,ipChecksum(ip,20));
    Bytes pseudo(12+n-34+(n&1));memcpy(pseudo.data(),ip+12,8);
    pseudo[9]=proto;putNetwork16(pseudo.data()+10,n-34);memcpy(pseudo.data()+12,port,n-34);
    putNetwork16(port+(proto==6?16:6),ipChecksum(pseudo.data(),pseudo.size()));
    memcpy(pseudo.data()+12,port,n-34);assert(!ipChecksum(pseudo.data(),pseudo.size()) && !ipChecksum(ip,20));
    return frame;
}
static void stress() {
    outgoing.clear();incoming.clear();assert(!allocations);limit=7;
    Worker w{};auto &h=w.htc;h.reoRingCount=1;
    const auto &ring=kReoDestinations[0];
    unsigned rd=0;
    auto queue=[&](unsigned i,const Bytes& b) {
       auto *d=h.dma.bytes()+ring.ring+(rd%128)*32; ++rd;
       unsigned off=h.dataOffset(i),pad=rd%4;
       putLittle(d,h.dma.deviceAddress(off),8);putLittle(d+4,1u|(i<<12),4);
       putLittle(d+16,b.size()<<3,4);auto *q=h.dma.bytes()+off;
       putLittle(q+16,pad<<26,4);putLittle(q+0x2c,2u<<8,4);putLittle(q+0x3c,1u<<31,4);
       putLittle(q+0x50,9,4);putLittle(q+0x60,0x4000,2);memcpy(q+0x6a,bss.bssid,6);
       memcpy(q+120+pad,b.data(),b.size());h.bar.regs[ring.head]=(rd%128)*8;
    };
    auto rx=[&](const Bytes& b){queue(rd%128,b);assert(w.poll() && !w.result && incoming.back()==b && !allocations);};
    auto tx=[&](const Bytes& b){unsigned idx=h.txHead/8; outgoing={b};assert(w.poll() && !w.result && outgoing.empty());assert(!memcmp(h.dma.bytes()+kTxBuffer+idx*kTxSlotBytes,b.data(),b.size()));};
    tx(payload(68,67,17,580,1));rx(payload(67,68,17,1100,2));tx(payload(68,67,17,580,3));rx(payload(67,68,17,1213,5));
    assert(w.trace.seen==15 && w.trace.dns && w.trace.mask && w.trace.router);
    tx(payload(55000,53,17,66));rx(payload(53,55000,17,82));
    assert(w.path.dnsReply==1 && w.path.dnsOk==1);
    tx(payload(55000,443,6,1514));rx(payload(443,55000,6,1513));
    assert(w.path.tx.tcp==1 && w.path.rx.tcp==1);
    unsigned n=0;
    for(unsigned i=0;i<50;i++){
        incoming.clear();std::vector<Bytes> expected;
        for(unsigned j=0;j<127;j++){expected.push_back(payload(443,55000,6,1514-j%7));queue(rd%128,expected.back());}
        assert(w.poll() && !w.result && incoming==expected && !allocations && !misaligned);n+=127;
    }
    printf("DORA=%u ACK=1213 DNS=%u TCP=1513/1514 + %u bulk exact REO->ifnet, retries=%u mbufs=%u\n",w.trace.seen,w.path.dnsReply,n,ace6t_wifi_net_rx_retry(),allocations);
    assert(n==6350 && !allocations);
    // Characterization only. This injects a second copy of the very same
    // completion *after* reuse. No such event has been observed on PLR110.
    HtcProbe p{};
    const auto t=payload(55100,443,6,94);
    auto post=[&](unsigned i){
        assert(p.plrDataSlot(p.bar.regs[kTclHead+4])==i);
        p.sendEthernet(t.data(),t.size(),false);
        p.bar.regs[kTclHead+4]=p.txHead;
    };
    auto completion=[&](const uint8_t *entry){
        memcpy(p.dma.bytes()+kTxReturnRing+p.txReturnTail*4,entry,32);
        p.bar.regs[kTxReturnHead]=(p.txReturnTail+8)%256;
        assert(p.drainTxReturns()==1);
    };
    uint8_t old[32]{};
    for(unsigned i=0;i<32;i++){
        post(i);
        auto *entry=p.dma.bytes()+kTclRing+i*32;
        if(!i)memcpy(old,entry,sizeof(old));
        completion(entry);assert(!p.txPending);
    }
    completion(old);assert(!p.txPending && p.plrInvalid==1);
    post(0); assert(p.txPending==1);
    completion(old);
    printf("Diagnostic only, duplicate stale WBM before reuse counted invalid=1, after reuse pending=0x%x completed=%u invalid=%u\n",p.txPending,p.plrCompleted,p.plrInvalid);
}
