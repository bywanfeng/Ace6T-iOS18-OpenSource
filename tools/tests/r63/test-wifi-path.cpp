// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <initializer_list>
uint32_t nativeDhcpSeen,nativeOffer,nativeAck;
#define IOLog(...) ((void)0)
#include "actual-path.inc"
static void dora(){
    DhcpTrace d{};
    uint8_t frame[340]{}, mac[6]{}, *ip=frame+14,*udp=ip+20,*b=udp+8,*opt=b+240;
    putNetwork16(frame+12,0x800);ip[0]=0x45;ip[9]=17;
    putNetwork16(ip+2,sizeof(frame)-14);
    putNetwork16(udp+4,sizeof(frame)-34);
    b[1]=1;b[2]=6;b[4]=1;b[236]=0x63;b[237]=0x82;b[238]=0x53;b[239]=0x63;
    const uint8_t opts[]={53,1,1,54,4,1,0,0,0,50,4,2,0,0,0,1,4,255,255,255,0,3,4,1,0,0,0,6,8,3,0,0,0,4,0,0,0,255};
    memcpy(opt,opts,sizeof opts);
    auto feed=[&](unsigned type, bool tx){
        opt[2]=type;
        b[0]=tx ? 1 : 2; b[16]=tx ? 0 : 2;
        putNetwork16(udp,tx?68:67);putNetwork16(udp+2,tx?67:68);
        d.observe(frame,sizeof frame,mac,tx);
    };
    feed(1,true);assert(d.seen==1);
    feed(2,false);assert(d.seen==3 && !d.router);
    feed(3,true);assert(d.seen==7 && !d.router);
    b[4]=2;feed(5,false);assert(d.seen==7 && !d.router);b[4]=1;
    opt[28]=255;feed(5,false);assert(d.seen==7 && !d.router);opt[28]=8;
    for (unsigned i=0; i<sizeof frame; i++) d.observe(frame,i,mac,false);
    assert(d.seen==7 && !d.router);
    feed(5,false);assert(d.seen==15 && d.router==1 && d.offered==2 && d.mask==0xffffff && d.dns==3);
    b[4]=2;feed(1,true);assert(d.seen==1 && !d.router && !d.mask && !d.dns);
    puts("PASS staged DHCP DORA options + mismatched xid, malformed, truncation, gateway, DNS and new transaction reset.");
}

int main(){
    dora();
    for(uint32_t original:{1u,0x2000000u,0x3ffffffu,0x5a5a5au}) {
        auto remaining=original;
        unsigned steps=0;
        while(remaining) {
            uint32_t before=remaining;
            auto batch=plrTakeChannels(remaining,true);
            assert(batch && !(batch & remaining) && (batch|remaining)==before);
            assert(__builtin_popcount(batch)<=2 && ++steps<=13);
        }
        remaining=original;
        assert(plrTakeChannels(remaining,false)==original && !remaining);
    }
    DhcpTrace d{};
    d.seen=15;d.router=1;d.offered=2;d.mask=0xffffff;
    PlrPath p{};
    uint8_t frame[64]{}, *ip=frame+14,*udp=ip+20;
    auto feed=[&](bool send){p.count(frame,sizeof frame,d,send);};
    putNetwork16(frame+12,0x806);putNetwork16(ip,1);putNetwork16(ip+2,0x800);
    ip[4]=6;ip[5]=4;ip[7]=1;ip[14]=2;ip[24]=1;
    feed(true);ip[7]=2;ip[14]=3;ip[24]=2;feed(false); assert(!p.arpReply);
    ip[14]=1;feed(false);feed(false);assert(p.arpAsk==1 && p.arpReply==1);
    memset(frame,0,sizeof frame);
    putNetwork16(frame+12,0x800);ip[0]=0x45;ip[9]=17;
    putNetwork16(ip+2,40); ip[12]=2;ip[16]=1;
    putNetwork16(udp,6789);putNetwork16(udp+2,53);putNetwork16(udp+4,20);
    udp[8]=3;feed(true);assert(p.tx.dns==1 && p.tx.offnet==1);
    ip[12]=1;ip[16]=2;putNetwork16(udp,53);putNetwork16(udp+2,6789);udp[10]=128;
    udp[8]=4;feed(false);assert(!p.dnsReply);
    udp[8]=3;
    for(unsigned i=0;i<54;i++)p.count(frame,i,d,false);
    assert(!p.dnsReply);feed(false);feed(false);assert(p.dnsReply==1);
    ip[0]=0x4f;feed(true);ip[0]=0x45;udp[4]=7;feed(true);
    assert(p.tx.dns==1);
    puts("PASS bounded channel groups, ARP matching, UDP/53 tuple and ID, late duplicate, short datagrams");
}
