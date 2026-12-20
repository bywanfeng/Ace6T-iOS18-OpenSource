// SPDX-License-Identifier: BSD-2-Clause-Patent
// Include after the r64 RAM DMA declarations and extracted HtcProbe.
int main() {
    HtcProbe h{}; h.reoRingCount=3;
    unsigned heads[3]{};
    unsigned bytes=0, frames=0;
    const auto packet=[&](unsigned ring,unsigned slot,unsigned length,unsigned mpdu,
                          unsigned msdu,unsigned pad=0) {
        const auto &r=kReoDestinations[ring];
        const unsigned off=h.dataOffset(slot);
        auto *d=h.dma.bytes()+r.ring+heads[ring]*32;
        putLittle(d,h.dma.deviceAddress(off),8);
        putLittle(d+4,1u|(slot<<12),4);
        putLittle(d+8,mpdu,4);
        putLittle(d+16,(length<<3)|msdu,4);
        putLittle(h.dma.bytes()+off+16,pad<<26,4);
        putLittle(h.dma.bytes()+off+60,1u<<31,4);
        h.dma.bytes()[off+120+pad]=uint8_t(slot);
        h.bar.regs[r.head]=++heads[ring]*8;
        return d;
    };
    const auto drain=[&](){
        return h.plrDrainRx([&](const uint8_t *p,unsigned n,bool error) {
            assert(!error && *p<128);
            ++frames; bytes+=n;
        },mac,false);
    };
    // Every L3 padding, several independent MSDUs in one MPDU. Ethernet
    // length 1514 includes the header; first/last are not continuation bits.
    for (unsigned k=0;k<4;++k) packet(0,k,1514,0,k,k);
    assert(!drain() && frames==4 && bytes==4*1514);
    packet(0,4,42,0,1u<<17); // drop
    packet(0,5,42,1u<<13,0);  // raw MPDU
    packet(0,6,42,1u<<8,0);   // 802.11 fragment
    packet(0,7,42,1u<<14,0);  // more 802.11 fragments
    packet(0,8,1800,0,4);     // first of a scatter chain
    packet(2,9,1514,0,3);     // independent valid fallback ring
    assert(!drain());
    packet(0,10,32,0,4);      // intermediate continuation
    auto *bad=packet(2,11,1514,0,0); *bad^=1;
    auto held=frames;
    assert(drain()==EPROTO && frames==held);
    *bad^=1;
    assert(!drain());
    packet(0,12,42,0,0);      // end of previous chain
    packet(0,13,1514,0,3);    // fresh frame immediately afterwards
    assert(!drain());
    printf("RX valid=7 delivered=%u extra raw/drop/fragment/scatter=%u reposted=%u\n",
           frames,frames-7,(h.refillHeads[0]+h.refillHeads[1])/2);
    assert(h.refillHeads[0]+h.refillHeads[1]==28);
#ifdef R64_CONTROL
    assert(frames==14);
#else
    assert(frames==7 && bytes==7*1514);
    assert(h.plrReceiveLayout().excluded==7 && h.plrReceiveLayout().raw==1 && h.plrReceiveLayout().frag==2);
    assert(h.plrReceiveLayout().drop==1 && h.plrReceiveLayout().chains==1 && h.plrReceiveLayout().pieces==3);
    assert(!h.plrReceiveLayout().pending && !h.plrReceiveLayout().shortChain);
    // A failure after seeing the first part cannot commit a pending tail.
    packet(0,14,42,0,4);
    auto *late=packet(2,15,42,0,0); *late^=1;
    assert(drain()==EPROTO && h.plrReceiveLayout().excluded==7 && !h.plrReceiveLayout().pending);
    *late^=1; assert(!drain() && frames==8 && h.plrReceiveLayout().pending==1);
    packet(0,16,42,0,0); packet(0,17,1514,0,3);
    assert(!drain() && frames==9 && h.plrReceiveLayout().excluded==9);
    assert(!h.plrReceiveLayout().pending && h.plrReceiveLayout().shortChain==1);
    printf("PASS compact MTU, 4 pads, independent MSDUs, rings, retries, split chains and counters\n");
#endif
}
