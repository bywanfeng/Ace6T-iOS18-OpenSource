// SPDX-License-Identifier: BSD-2-Clause-Patent
// RAM-only ifnet stand-in. Exercise generated output/dequeue ownership,
// never sockets, a device interface or an access point.
#include <cassert>
#include <cstring>
#include <cstdio>
#include <cerrno>
#include <cstdint>
#include <deque>
#include <vector>
using ifnet_t = int;
using mbuf_tag_id_t = unsigned;
struct Packet { Packet *next{}; unsigned generation{}, releases{}, value{}; };
using mbuf_t = Packet *;
std::deque<Packet *> stack;
bool held, linked=true, online=true, radioOn=true;
int lock, interface=1;
unsigned txCount, joinGeneration=1, restarts;
mbuf_t txHead,txTail;
constexpr unsigned ETHER_HDR_LEN=14, kEtherFrameMax=1514, DLT_EN10MB=1;
#define MBUF_DONTWAIT 0
int failure=-1, advisory=0;
void IOLockLock(int){assert(!held);held=true;}
void IOLockUnlock(int){assert(held);held=false;}
mbuf_t mbuf_nextpkt(mbuf_t p){return p->next;}
void mbuf_setnextpkt(mbuf_t p,mbuf_t n){p->next=n;}
void mbuf_freem(mbuf_t p){assert(!held && !p->releases++);}
void mbuf_freem_list(mbuf_t p){while(p){mbuf_freem(p);p=p->next;}}
unsigned mbuf_pkthdr_len(mbuf_t){return 14;}
int mbuf_copydata(mbuf_t p,int,unsigned,uint8_t *out){
    memcpy(out,&p->value,sizeof(p->value));
    return 0;
}
void bpf_tap_out(int,int,mbuf_t,void*,int){}
void ifnet_stat_increment_out(int,int,unsigned,int){}
int mbuf_tag_allocate(mbuf_t p,unsigned,int,size_t len,int,void **out){
    assert(!held && len==4);
    if ((int)p->value==failure) return ENOMEM;
    *out=&p->generation;
    return 0;
}
int mbuf_tag_find(mbuf_t p,unsigned,int,size_t *n,void **ptr){
    *n=4; *ptr=&p->generation; return 0;
}
int ifnet_enqueue(int,mbuf_t p){
    assert(!held);
    while(p){auto *next=p->next;p->next=nullptr;stack.push_back(p);p=next;}
    return advisory;
}
int ifnet_dequeue(int,mbuf_t *p){
    assert(!held);
    if (stack.empty()) return EAGAIN;
    *p=stack.front();stack.pop_front();return 0;
}
void ifnet_start(int){assert(!held); ++restarts;}
template<class... T>void IOLog(const char*,T...){}
#include "actual-data.inc"
constexpr unsigned kTxEntries=32;
bool ace6t_wifi_net_commit_tx(uint32_t,unsigned,void(*)(void*),void*);
struct HtcProbe {
    unsigned txHead=0, txPending=0, flushes=0;
    void flushTxDoorbell(){assert(held);++flushes;}
#include "actual-ring.inc"
int main(){
    HtcProbe radio{};
    for(unsigned i=0;i<32;i++) {
        radio.txHead=i*8;
        assert(radio.dataTxAvailableWithTail(i*8));
        assert(!radio.dataTxAvailableWithTail(((i+1)%32)*8));
        radio.txPending=1u<<i;
        assert(!radio.dataTxAvailableWithTail(i*8));
        radio.txPending=0;
    }
#ifdef R62
    assert(radio.dataTxAvailableWithTail(256) && radio.dataTxAvailableWithTail(7));
    puts("R62 malformed tail admits dequeue");
#else
    assert(!radio.dataTxAvailableWithTail(256) && !radio.dataTxAvailableWithTail(7));
    radio.txHead=256; assert(!radio.dataTxAvailableWithTail(128));
    radio.txHead=248;radio.txPending=8;
    auto batch=radio.plrBegin();
    radio.txHead=8;radio.txPending|=0x80000001;
    assert(!radio.plrCommit(batch,joinGeneration-1,2) && !radio.flushes);
    assert(radio.txHead==248 && radio.txPending==8 && plrTxStale==2);
    radio.txHead=0;radio.txPending|=0x80000000;
    assert(radio.plrCommit(batch,joinGeneration,1) && radio.flushes==1);
    assert(!radio.txHead && radio.txPending==0x80000008);
    puts("R63 malformed tail blocked, stale batch rolled back before doorbell, live ownership preserved");
#endif
    std::vector<Packet> v(513);
    for(unsigned i=0;i<v.size();++i) {
        v[i].value=i;
        if (i) v[i-1].next=&v[i];
    }
    uint8_t buf[64];
    auto drain=[&](unsigned n) {
        for(unsigned i=0;i<n;i++){
            assert(ace6t_wifi_net_next_tx(buf,sizeof(buf))==14);
            unsigned index;memcpy(&index,buf,4);assert(index==i);
#ifndef R62
            if (restarts) {restarts=0;plrTxStart(1);}
#endif
        }
        assert(!ace6t_wifi_net_next_tx(buf,sizeof(buf)) && !txCount && stack.empty());
        for(const auto &p:v)assert(p.releases==1);
    };
#ifdef R62
    assert(output(1,v.data())==ENOBUFS && txCount==512 && v[512].releases==1);
    drain(512);
    puts("R62 513 synthetic packets: 512 handed to worker, 1 dropped, ENOBUFS");
#else
    assert(!output(1,v.data()));plrTxStart(1);
    assert(txCount==64 && stack.size()==449 && plrHeld==1);
    drain(513);
    assert(plrHeld && plrHeld==plrResumed);
    Packet late{}, next{};
    assert(!output(1,&late)); ++joinGeneration;
    advisory=77;
    assert(output(1,&next)==77); // preserve classq advisory, no double free
    plrTxStart(1);
    assert(late.releases==1 && plrTxStale==3 && txCount==1 && plrQueueErr==1);
    assert(ace6t_wifi_net_next_tx(buf,sizeof(buf))==14 && next.releases==1);
    Packet a{},b{};
    a.next=&b; failure=b.value=10;
    assert(output(1,&a)==ENOMEM && a.releases==1 && b.releases==1 && stack.empty());
    linked=false; Packet off{};
    assert(output(1,&off)==ENETDOWN && off.releases==1);
    printf("R63 513 delivered once, %u pressure/resume pairs, stale generation rejected, advisory preserved\n",plrHeld);
#endif
}
