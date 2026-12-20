// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host fixtures for the actual control and CE paths. There is no radio.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstddef>
#include <cerrno>
#include <cstring>
#include <initializer_list>
#include <sys/types.h>
#include "Ace6tWifiNet.h"
#include "WifiScan.h"
#include "WifiScanResult.h"
constexpr int IFNAMSIZ=16, ETHERMTU=1500, ETHER_HDR_LEN=14, kMillisecondScale=1;
using mbuf_t=void *;
using ifnet_t=int;
int lock=1, interface=1;
bool held;
void IOLockLock(int){assert(!held); held=true;}
void IOLockUnlock(int){assert(held); held=false;}
void mbuf_freem_list(void *){assert(!held);}
void *IOMallocZero(size_t n){return calloc(1,n);}
void IOFree(void *p, size_t){free(p);}
uint32_t wifiDaemonPid, registryOpens, logEvents[42], carrierUp, carrierDown;
void postLinkEvent(int, bool active){assert(!held); if (active) ++carrierUp; else ++carrierDown;}
void postEvent(unsigned n, const void * = nullptr, unsigned = 0){assert(!held && n < 42); ++logEvents[n];}
void postSignalEvent(int){assert(!held);}
void postBssid(const uint8_t *){assert(!held);}
void postAssociationEvent(const uint8_t * = nullptr){postEvent(9);}
void postAssociationDown(){postEvent(4);}
template<typename... T> void IOLog(const char *, T...){}
uint64_t ticks=1000;
uint64_t mach_absolute_time(){return ticks;}
uint64_t mach_continuous_time(){return ticks;}
void absolutetime_to_nanoseconds(uint64_t n, uint64_t *out){*out=n;}
void clock_interval_to_deadline(unsigned n,int,uint64_t *out){*out=ticks+n;}
void IOSleep(unsigned n){ticks+=n;}
using proc_t=int;
int daemonId=43;
int proc_pid(int id){return id;}
void proc_name(int id,char *name,unsigned len){strlcpy(name,id==daemonId?"wifid":"other",len);}
void proc_iterate(unsigned,int(*fn)(int,void*),void*ctx,void*,void*){
    assert(!held); if(daemonId) fn(daemonId,ctx);
}
void (*duringCopy)();
bool copyFault;
int copyin(user_addr_t ptr,void *out, size_t n){
    assert(!held);
    if (copyFault || !ptr) return EFAULT;
    memcpy(out,reinterpret_cast<const void *>(ptr),n);
    if(duringCopy){auto fn=duringCopy; duringCopy=nullptr; fn();}
    return 0;
}
int copyout(const void *p,user_addr_t ptr,size_t n){
    assert(!held && ptr);
    memcpy(reinterpret_cast<void *>(ptr),p,n);return 0;
}
struct Memory {
    uint8_t storage[0x94000]{};
    uint8_t *bytes(){return storage;}
} dma;
struct Bar {
    uint32_t head=0, writes=0, last[2]{};
    uint32_t read(unsigned){return head;}
    void write(uint32_t, uint32_t v){last[(writes++)&1]=v;}
} bar;
void invalidateWlanReceive(const uint8_t *p,unsigned n){assert(n && p+n<=dma.storage+sizeof(dma.storage));}
int fault;
int serviceData(){return fault;}
uint32_t fwTrace, testPeerStateBits, snapshot[1], Phase, refillError;
unsigned wmiEndpoint=1, wmiCredits;
char testSsid[1];
uint8_t testBssid[6];
void observeWlanDebug(const uint8_t *,unsigned){assert(false);}
#include "stage.inc"

int power(unsigned on, unsigned bytes=24, unsigned radios=1) {
    uint32_t payload[]={1,radios,on,0,0,0};
    Request q{}; q.type=Power; q.data=user_addr_t(payload); q.length=bytes;
    return setRequest(interface,q);
}
unsigned get(unsigned type) {
    uint32_t data[6]{};
    Request q{}; q.type=type; q.data=user_addr_t(data); q.length=sizeof(data);
    assert(!getRequest(q) && data[0]==1);
    if (type==Power) assert(data[1]==1);
    return type==Power ? data[2] : data[1];
}
int join() {
    AssociationRequest payload{}; payload.version=1; payload.ssidBytes=1; payload.ssid[0]='x';
    Request q{}; q.type=Associate; q.length=sizeof(payload); q.data=user_addr_t(&payload);
    return setRequest(interface,q);
}
int scan(bool cached=false) {
    uint8_t payload[0x48]{}; payload[0x34]=cached?3:1;
    Request q{}; q.type=Scan; q.length=sizeof(payload); q.data=user_addr_t(payload);
    return setRequest(interface,q);
}
void cycle() {assert(!power(0) && !power(1));}
void turnOff() {assert(!power(0));}
void disconnect() {
    Request q{}; q.type=Disassociate;
    assert(!setRequest(interface,q));
}
void namedResult() {
    Result out{};
    Request q{}; q.type=ScanResult; q.data=user_addr_t(&out); q.length=0x8d8;
    assert(!getRequest(q) && out.ssid_length==1 && out.ssid[0]=='x');
    assert(getRequest(q)==EIO);
}
void controls() {
    boot(); assert(get(Power)==1);
    assert(!initial() && bootSurveys==1 && cacheCount==1);
    namedResult();
    assert(rateAttempts(ETIMEDOUT,joinGeneration)==7);
    assert(rateAttempts(ECANCELED,joinGeneration)==4);
    assert(rateAttempts(ETIMEDOUT,joinGeneration+1)==4);
    Ace6tWifiScanRequest survey{};
    Ace6tWifiJoinRequest j{};
    Ace6tWifiBss b{};
    assert(!ace6t_wifi_net_scan_request(survey) && wifiDaemonPid==43);
    daemonId=55; ticks+=1100; assert(!ace6t_wifi_net_scan_request(survey));
    duringCopy=cycle;
    int stale=join();
    printf("daemon=%u stale_join=%d queued=%d ",wifiDaemonPid,stale,joinPending);
#ifdef PLR_CONTROL
    assert(rateAttempts(EPROTO,joinGeneration)==7);
    assert(wifiDaemonPid==43 && !stale && joinPending);
    assert(ace6t_wifi_net_join_request(j,b));
    ace6t_wifi_net_join_failed(j.generation,ETIMEDOUT);
    assert(!ace6t_wifi_net_link_up(b,j.generation));
    assert(get(State)==4);
    assert(!scan(true) && !join()); ace6t_wifi_net_stop();
    assert(cachedScan && joinPending && !get(Power));
    assert(power(1)==0 && !get(Power));
    puts("R61 timeout_then_late_up=1 stopped_pending=1 offline_set_on=0");
#else
    assert(rateAttempts(EPROTO,joinGeneration)==4);
    assert(wifiDaemonPid==55 && stale==ENETDOWN && !joinPending);
    duringCopy=disconnect;
    assert(join()==ENETDOWN && !joinPending);
    daemonId=0; ticks+=1100; assert(!ace6t_wifi_net_scan_request(survey) && !wifiDaemonPid);
    assert(get(Power) && !get(State));
    duringCopy=cycle;
    assert(scan()==ENETDOWN && !scanPending);
    assert(power(0,11)==EINVAL && power(2)==EINVAL && power(0,24,0)==EINVAL);
    uint32_t shortReply[2]{};
    Request q{}; q.type=Power; q.length=sizeof(shortReply); q.data=user_addr_t(shortReply);
    assert(getRequest(q)==EINVAL && !shortReply[0]);
    copyFault=true; assert(power(0)==EFAULT); copyFault=false;
    assert(get(Power)==1);
    assert(!join() && get(State)==2 && ace6t_wifi_net_join_request(j,b));
    const auto n=logEvents[kPowerEvent];
    assert(!power(1,12) && logEvents[kPowerEvent]==n && connecting);
    ace6t_wifi_net_join_failed(j.generation,ETIMEDOUT);
    assert(!get(State) && get(Power)==1 && get(AssociateResult)==9);
    assert(ace6t_wifi_net_link_up(b,j.generation)==ENETDOWN && !carrierUp);
    assert(!join() && ace6t_wifi_net_join_request(j,b));
    const auto old=j.generation;
    cycle();
    assert(!join() && ace6t_wifi_net_join_request(j,b) && j.generation!=old);
    ace6t_wifi_net_join_failed(old,ETIMEDOUT);
    assert(ace6t_wifi_net_link_up(b,old)==ENETDOWN && connecting && !get(AssociateResult));
    assert(!ace6t_wifi_net_link_up(b,j.generation) && get(State)==4 && carrierUp==1);
    ace6t_wifi_net_join_failed(j.generation,ETIMEDOUT);
    assert(get(AssociateResult)==1 && get(State)==4);
    assert(!power(0) && !get(Power) && !get(State) && carrierDown==1);
    const auto off=logEvents[kPowerEvent];
    assert(!power(0) && off==logEvents[kPowerEvent]);
    assert(scan()==ENETDOWN && join()==ENETDOWN);
    duringCopy=turnOff;
    assert(power(1)==ECANCELED && !get(Power));
    ace6t_wifi_net_stop(); boot(); assert(!get(Power));
    assert(initial()==ECANCELED && bootSurveys==1 && !cacheCount);
    assert(!power(1) && !scan() && ace6t_wifi_net_scan_request(survey));
    b.frequency=2472; b.ssidBytes=1; b.ssid[0]='x';
    ace6t_wifi_net_scan_complete(&b,1,0);
    namedResult();
    assert(!scan() && ace6t_wifi_net_scan_request(survey));
    cycle();
    assert(!get(State)); // previous scan still draining
    assert(!scan() && !ace6t_wifi_net_scan_request(survey));
    ace6t_wifi_net_scan_complete(&b,1,0);
    assert(!cacheCount && ace6t_wifi_net_scan_request(survey));
    ace6t_wifi_net_scan_complete(nullptr,0,ETIMEDOUT);
    assert(!get(State) && get(Power)==1);
    assert(!scan(true) && !join() && !get(AssociateResult));
    const auto a=logEvents[kAssociateEvent], p=logEvents[kPowerEvent];
    ace6t_wifi_net_stop();
    assert(!get(Power) && !get(State) && !cachedScan && !joinPending && !scanPending);
    assert(get(AssociateResult)==2 && logEvents[kAssociateEvent]==a+1 && logEvents[kPowerEvent]==p+1);
    assert(power(1)==ENETDOWN && !get(Power));
    puts("PASS initial scan, explicit OFF, manual scan after ON, daemon replacement, stale copies, stop and offline rejection");
#endif
}

void phy() {
    for (auto f:{2472u,5180u}) {
        Ace6tWifiBss b{}; b.frequency=f;
        const bool ng=f<5000;
        const JoinChannel ch={1,1,true,!ng,ng};
        b.ies[0]=61; b.ies[1]=22; b.ies[2]=ng?13:36; b.ieBytes=24;
        b.ies[3]=ng?7:5;
        const auto a=planHighRatePhy(b,ch,1), c=planHighRatePhy(b,ch,2);
        printf("frequency=%u HT20=%u HT40=%u\n",f,a.phyMode,c.phyMode);
        assert(a.bwMhz==20 && c.bwMhz==40 && a.center==f && c.center==(ng?2462u:5190u));
#ifdef PLR_CONTROL
        assert(a.phyMode==(ng?4u:5u) && c.phyMode==(ng?6u:7u));
#else
        assert(a.phyMode==(ng?5u:4u) && c.phyMode==(ng?7u:6u));
#endif
        assert(peer(b,a,true,false)==a.phyMode && peer(b,c,true,false)==c.phyMode);
        assert(planHighRatePhy(b,ch,0).phyMode==unsigned(ng));
        if (!ng) {
            b.ies[24]=192; b.ies[25]=5; b.ieBytes+=7;
            for (unsigned expect:{8u,9u,10u}) {
                if (expect==10) {b.ies[26]=1; b.ies[27]=42;}
                const auto v=planHighRatePhy(b,ch,expect==8?1:2);
                assert(v.phyMode==expect && peer(b,v,true,true)==expect);
            }
        }
    }
}

void ce() {
    Htc h{};
    Htc::Frame frame;
    auto put=[](unsigned i, unsigned length, unsigned payload, unsigned trailer=0) {
        putLittle(dma.bytes()+kCe2.statusMemory+i*16, length<<16,4);
        auto *p=dma.bytes()+kCe2.buffers+i*kCe2.stride;
        p[0]=1; p[1]=trailer?2:0; putLittle(p+2,payload,2); p[4]=trailer;
        p[8]=1; p[9]=4; p[12]=1; p[13]=3;
    };
    auto read=[&](unsigned ms){return h.receive(frame,[]{},ms);};
    put(0,16,9,8); put(1,16,8,8); bar.head=8;
#ifdef PLR_CONTROL
    assert(read(40)==EPROTO && read(40)==EPROTO && !bar.writes && !wmiCredits);
    puts("R61 repeated EPROTO on one malformed frame, zero progress");
#else
    assert(!read(40) && frame.frameBytes==16 && wmiCredits==3 && bar.writes==2);
    assert(read(0)==ETIMEDOUT && !frame.payload && bar.writes==4);
    put(2,5,0); put(3,16,7,8); put(4,16,8); bar.head=20;
    assert(read(0)==ETIMEDOUT && !frame.payload && bar.writes==6);
    assert(!read(40) && frame.bytes==8 && bar.writes==8 && wmiCredits==3);
    assert(read(0)==ETIMEDOUT && bar.writes==10);
    put(5,0,0); bar.head=24;
    assert(read(2)==ETIMEDOUT && bar.writes==10);
    put(5,kCe2.maxBytes+1,1);
    assert(read(2)==EPROTO && !frame.payload && bar.writes==10);
    put(5,16,8); bar.head=1;
    assert(read(2)==EPROTO && bar.writes==10);
    bar.head=24; fault=EPROTO;
    assert(read(2)==EPROTO && refillError==EPROTO && bar.writes==10);
    fault=0;
    for(unsigned i=5; i<5+kRxEntries; ++i) {
        put(i%kRxEntries,8,10); bar.head=((i+1)%kRxEntries)*4;
        assert(read(0)==(i+1==5+kRxEntries?EPROTO:ETIMEDOUT));
        assert(bar.last[0]==bar.head && bar.last[1]==(i%kRxEntries)*2);
        assert(!frame.payload && wmiCredits==3);
    }
    puts("PASS CE drop, valid successor, bounded run, timeout, credits, wrap and fatal refusal");
#endif
}

int main(){phy(); ce(); controls();}
