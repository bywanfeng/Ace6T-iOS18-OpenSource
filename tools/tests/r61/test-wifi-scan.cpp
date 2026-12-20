// SPDX-License-Identifier: BSD-2-Clause-Patent
// Run staged IO80211 and WMI command generation only. All arrays are fixtures.
#include <cassert>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <sys/types.h>
#include "Ace6tWifiNet.h"
#include "WifiScan.h"
#include "WifiScanResult.h"

#define IFNAMSIZ 16
using Result = sheng_wifi_scan_result;
using mbuf_t = void *;
constexpr unsigned kScanEvent = 10, kPowerEvent = 1;
uint32_t joinGeneration, associationResult, lastUnsupType;
uint32_t resultsRead, scansCompleted, lastScanError;
uint32_t plrScanShort, plrScanPrefix, plrScanStale, plrScanBusy;
unsigned cacheCount, cursor, events;
bool online=true, radioOn=true, linked, scanPending, scanRunning, cachedScan;
bool joinPending, connecting;
Ace6tWifiBss cache[kAce6tWifiMaxBss], scanResults[kAce6tWifiMaxBss], connectedBss;
Ace6tWifiScanRequest pendingScan;
Ace6tWifiJoinRequest pendingJoin;
int lock;
bool held;
void IOLockLock(int) { assert(!held); held = true; }
void IOLockUnlock(int) { assert(held); held = false; }
void postEvent(unsigned code) { assert(!held); events += code == kScanEvent; }
void postSignalEvent(int32_t) { assert(!held); }
void postAssociationDown() { assert(false); }
void postAssociationEvent() { assert(false); }
void postLinkEvent(int,bool) { assert(false); }
mbuf_t clearLinkLocked() { assert(held && !linked); return nullptr; }
void mbuf_freem_list(mbuf_t) { assert(false); }
void plrWlanSnapshot() {}
template<class... T> void IOLog(const char*, T...) {}
uint64_t now=75000000000ull;
uint64_t mach_absolute_time(){return now;}
uint64_t mach_continuous_time(){return now;}
void absolutetime_to_nanoseconds(uint64_t value,uint64_t *dest){*dest=value;}
user_addr_t failAddress;
int copyin(user_addr_t src,void *dest,size_t n) {
    assert(!held && n);
    if (!src || src == failAddress) return EFAULT;
    memcpy(dest,reinterpret_cast<const void*>(src),n);
    return 0;
}
int copyout(const void *src,user_addr_t dest,size_t n) {
    assert(!held && n && n<=sizeof(Result));
    memcpy(reinterpret_cast<void*>(dest),src,n);
    return 0;
}
#include "wifi-scan.inc"

struct ScanSet {
    Request q{};
    uint8_t buffer[0x1598]{};
    unsigned countAt;
    explicit ScanSet(bool multi=false, bool cached=false) : countAt(multi?0x210:0x44) {
        q.type=multi?ScanMultiple:Scan;
        q.length=multi?0x14e8:0x1598;
        q.data=reinterpret_cast<user_addr_t>(buffer);
        putLittle(buffer,1,4);
        putLittle(buffer+(multi?0x200:0x34),cached?3:1,4);
    }
    void add(unsigned ch, unsigned flags) {
        const unsigned n=le32(buffer+countAt);
        assert(n<400);
        const RadioChannel value{1,ch,flags};
        memcpy(buffer+countAt+4+n*12,&value,12);
        putLittle(buffer+countAt,n+1,4);
    }
    int submit() const {return setRequest(0,q);}
};

bool poll(Ace6tWifiScanRequest &f) {return ace6t_wifi_net_scan_request(f);}
void clear() {
    Request q{}; q.type=ScanCacheClear;
    assert(!setRequest(0,q));
}
void power(unsigned on) {
    uint32_t w[]={1,1,on};
    Request q{}; q.type=Power; q.length=sizeof(w); q.data=reinterpret_cast<user_addr_t>(w);
    assert(!setRequest(0,q));
}
int get(Result &out) {
    Request q{}; q.type=ScanResult; q.data=reinterpret_cast<user_addr_t>(&out); q.length=0x8d8;
    return readScanResult(q);
}
Ace6tWifiBss make(unsigned mhz, unsigned n) {
    Ace6tWifiBss b{};
    b.frequency=mhz; b.seenAt=now; b.ssidBytes=1; b.ssid[0]=uint8_t(n); b.bssid[5]=uint8_t(n);
    return b;
}
unsigned wmi(const Ace6tWifiScanRequest &f, unsigned expected=0, unsigned capacity=26) {
    uint8_t data[16+4+26*28]{};
    const int length=assemble(f,capacity,data);
    const unsigned n=le32(data+4+16*4);
    assert(n && n<=capacity && length==212+int(n)*4);
    assert(le16(data)==168 && le16(data+2)==77);
    assert(le32(data+4+14*4)==0x800011);  // passive only
    assert(le16(data+172)==n*4 && le16(data+174)==16);
    assert(le16(data+176+4*n)==0 && le16(data+178+4*n)==19); // no directed probe list
    if (expected) assert(n==1 && le32(data+176)==expected);
    return n;
}

int main() {
    static_assert(sizeof(Request)==40 && sizeof(RadioChannel)==12);
    Ace6tWifiScanRequest filter{};
    Result r{};
    assert(wmi(filter)==26 && wmi(filter,0,12)==12); // unchanged boot survey
    unsigned total=0;
    for (bool multi : {false,true}) {
        const auto start=total;
        for (uint32_t f : kAce6tWifiChannels) {
            ScanSet one(multi); auto ch=channelFor(f);
            one.add(ch.number,ch.flags|0x80);
            assert(!one.submit() && poll(filter));
            total+=wmi(filter);
            Ace6tWifiBss b=make(f,1);
            ace6t_wifi_net_scan_complete(&b,1,0);
            assert(!get(r) && get(r)==EIO);
        }
        printf("SET %u fixture x26 generated %u frequencies\n", multi?86u:10u,total-start);
#ifdef PLR_R60_CONTROL
        assert(total-start==676);
#else
        assert(total-start==26);
#endif
    }
    clear();
    ScanSet empty(false,true);
    assert(!empty.submit());
    const bool wrongSurvey=poll(filter);
    if (wrongSurvey) ace6t_wifi_net_scan_complete(nullptr,0,0);
    ScanSet single; single.add(1,0x0a);
    assert(!single.submit() && poll(filter));
    power(0); power(1);
    auto old=make(2412,4);
    ace6t_wifi_net_scan_complete(&old,1,0);
    const bool stale=!get(r);
    printf("52 one-channel SETs produced %u WMI channel entries, empty_cache_started_survey=%u late_power_reply=%u\n",
           total,unsigned(wrongSurvey),unsigned(stale));
    fflush(stdout);
#ifdef PLR_R60_CONTROL
    assert(total==1352 && wrongSurvey && stale);
#else
    assert(total==52 && !wrongSurvey && !stale);
    assert(!scanPending && !scanRunning);

    for (bool multi : {false,true}) {
        clear();
        ScanSet query(multi,true), fresh(multi);
        fresh.add(6,0x0a);
        assert(!fresh.submit() && !query.submit() && get(r)==EIO && poll(filter));
        wmi(filter,2437);
        const unsigned before=events;
        assert(!query.submit() && !scanPending);
        auto a=make(2437,1);
        ace6t_wifi_net_scan_complete(&a,1,0);
        assert(events==before+1 && !get(r) && r.ssid[0]==1 && get(r)==EIO);
        now+=1000000000;
        ScanSet other(multi); other.add(36,0x12); other.add(36,0x12); other.add(1,0x2002);
        assert(!other.submit() && poll(filter));
        wmi(filter,5180);
        auto b=make(5180,2);
        ace6t_wifi_net_scan_complete(&b,1,0);
        assert(cacheCount==2 && !get(r) && r.ssid[0]==2 && get(r)==EIO);
        assert(!query.submit() && !poll(filter));
        assert(!get(r) && r.ssid[0]==2 && !r.age_ms);
        assert(!get(r) && r.ssid[0]==1 && r.age_ms==1000 && r.timestamp==now-1000000000);
        assert(get(r)==EIO);
        ScanSet cachedOne(multi,true); cachedOne.add(6,0x0a);
        assert(!cachedOne.submit() && !get(r) && r.ssid[0]==1 && get(r)==EIO && !poll(filter));
        // One BSSID moved to another channel. Do not retain its old row.
        assert(!fresh.submit() && poll(filter));
        auto moved=make(2437,2);
        ace6t_wifi_net_scan_complete(&moved,1,0);
        assert(cacheCount==1 && cache[0].frequency==2437);
        assert(!other.submit() && poll(filter));
        ace6t_wifi_net_scan_complete(nullptr,0,0);
        assert(get(r)==EIO && cacheCount==1);
        assert(!other.submit() && poll(filter));
        const auto completed=scansCompleted;
        const auto oldEvents=events;
        clear(); ace6t_wifi_net_scan_complete(&b,1,0);
        assert(!cacheCount && events==oldEvents+1 && scansCompleted==completed);
        // A request made after re-enable must survive the stale completion.
        assert(!fresh.submit() && poll(filter));
        power(0); assert(fresh.submit()==ENETDOWN);
        power(1); assert(!other.submit());
        ace6t_wifi_net_scan_complete(&a,1,0);
        assert(!cacheCount && events==oldEvents+1 && scansCompleted==completed && poll(filter));
        wmi(filter,5180);
        ace6t_wifi_net_scan_complete(&b,1,0);
        assert(!get(r) && r.ssid[0]==2 && get(r)==EIO);
        // A failed survey cannot relabel the surviving cache as fresh.
        assert(!fresh.submit() && poll(filter));
        ace6t_wifi_net_scan_complete(&a,1,ETIMEDOUT);
        assert(lastScanError==ETIMEDOUT && get(r)==EIO && cacheCount==1);
        assert(!query.submit() && !poll(filter) && !get(r) && r.ssid[0]==2 && get(r)==EIO);
        ScanSet unsupported(multi);
        unsupported.add(1,0x2002); unsupported.add(14,0x0a); unsupported.add(1,0x1a);
        assert(!unsupported.submit() && !poll(filter) && get(r)==EIO && cacheCount==1);
        plrAvailableChannels=12;
        ScanSet capped(multi); capped.add(2,0x0a);
        assert(!capped.submit() && !poll(filter) && get(r)==EIO);
        capped.add(1,0x0a);
        assert(!capped.submit() && poll(filter));
        wmi(filter,2412,12);
        ace6t_wifi_net_scan_complete(nullptr,0,0);
        plrAvailableChannels=kAce6tWifiChannelCount;
        ScanSet list(multi);
        for (unsigned i=0;i<400;++i) list.add(i==399?1:36,i==399?0x0a:0x12);
        assert(!list.submit() && poll(filter) && wmi(filter)==2);
        ace6t_wifi_net_scan_complete(nullptr,0,0);
        list.q.length=list.countAt+4+400*12-1;
        assert(list.submit()==EINVAL && !scanPending);
        list.q.length=sizeof(list.buffer);
        putLittle(list.buffer+list.countAt,401,4);
        assert(list.submit()==EINVAL && !scanPending);
        putLittle(list.buffer+list.countAt,400,4);
        failAddress=list.q.data+list.countAt+4+16*12;
        assert(list.submit()==EFAULT && !scanPending);
        failAddress=0;
        assert(!single.submit() && poll(filter));
        uint8_t hdr[68]{},beacon[39]{};
        beacon[0]=0x80; beacon[36]=0; beacon[37]=1; beacon[38]=7;
        uint32_t named=0; unsigned heard=0;
        putLittle(hdr+64,5180,4);
        assert(!collectBeacon(hdr,beacon,sizeof(hdr),sizeof(beacon),filter,heard,named));
        putLittle(hdr+64,2412,4);
        assert(collectBeacon(hdr,beacon,sizeof(hdr),sizeof(beacon),filter,heard,named));
        assert(heard==1 && named==1);
        ace6t_wifi_net_scan_complete(scanResults,heard,0);
    }
    // Full cache and fresh rows competing for the last slots.
    assert(!ScanSet().submit() && poll(filter));
    for (unsigned i=0; i<kAce6tWifiMaxBss; ++i) scanResults[i]=make(5180,i+1);
    ace6t_wifi_net_scan_complete(scanResults,kAce6tWifiMaxBss,0);
    assert(!single.submit() && poll(filter));
    for (unsigned i=0;i<16;++i) scanResults[i]=make(2412,i+150);
    ace6t_wifi_net_scan_complete(scanResults,16,0);
    for (unsigned i=0;i<16;++i) assert(!get(r) && r.ssid[0]==i+150);
    assert(get(r)==EIO && cacheCount==128 && cache[16].ssid[0]==1 && cache[127].ssid[0]==112);
    puts("PASS staged single and multiple requests, passive TLVs, cache scope, reset, late replies and refusal cases");
#endif
}
