// SPDX-License-Identifier: BSD-2-Clause-Patent
// Uses the R61 generated scan fixture and the same request/get routines.
int main() {
    ScanSet broad, named, cached(false,true);
    Ace6tWifiScanRequest filter;
    Result r{};
    const auto survey = [&](const ScanSet &s, unsigned rows) {
        assert(!s.submit() && poll(filter));
        for(unsigned i=0;i<rows;++i) scanResults[i]=make(5180,i+1);
        ace6t_wifi_net_scan_complete(scanResults,rows,0);
    };
    const auto enumerate = [&] {
        unsigned n=0; while(!get(r)) assert(++n<=128);
        return n;
    };
    survey(broad,22);
    assert(enumerate()==22);
    now+=3000000000ull;
    putLittle(named.buffer+16,1,4);named.buffer[20]=1;
    survey(named,1);
    assert(enumerate()==1);
#ifndef R62
    assert(enumerate()==1); // rewind must not leak unrelated names
#endif
    assert(!cached.submit() && !poll(filter));
    unsigned preserved=enumerate();
    assert(!broad.submit());
    const bool air=poll(filter);
    printf("names held after directed scan=%u, repeated broad survey sent to firmware=%u\n",
           preserved,unsigned(air));
#ifdef R62
    assert(preserved==1 && air);
#else
    assert(preserved==22 && !air);
    assert(!get(r) && r.ssid[0]==1 && !r.age_ms);
    assert(!get(r) && r.age_ms==3000);
    now+=20000000000ull;
    survey(broad,5);
    assert(enumerate()==22);
    now+=50000000000ull;
    assert(!cached.submit() && !poll(filter) && !enumerate());
    survey(broad,5);
    assert(enumerate()==5);
    clear();
    survey(broad,3);
    linked=true;
    plrLinkSince=now; now+=2000000000ull;
    ScanSet one; one.add(36,0x12);
    assert(!one.submit() && !poll(filter) && enumerate()==3);
    now+=25000000000ull;
    assert(!one.submit() && poll(filter));
    ace6t_wifi_net_scan_complete(nullptr,0,ETIMEDOUT);
    assert(get(r)==EIO && get(r)==EIO);
    linked=false;
    power(0);power(1);
    assert(!cached.submit() && !poll(filter) && !enumerate());
    survey(broad,1);
    assert(enumerate()==1);
    now+=45000000000ull;
    cache[1]=make(2437,1);cache[1].bssid[5]=2;cache[1].rssi=-90;
    cache[0].rssi=-20; cacheCount=2;
    pendingJoin={}; pendingJoin.ssidBytes=1;pendingJoin.ssid[0]=1;
    pendingJoin.bssid[5]=1; joinPending=true;
    Ace6tWifiJoinRequest join{};
    Ace6tWifiBss choice{};
    assert(ace6t_wifi_net_join_request(join,choice) && choice.frequency==2437);
    pendingJoin=join;joinPending=true;now+=45000000000ull;
    assert(ace6t_wifi_net_join_request(join,choice) && !choice.frequency);
    puts("PASS expired BSSID omitted on both join passes, filtered rewind");
    puts("PASS real ages, expiry, single missed sweep, no stale success on timeout, DHCP settle, OFF/ON");
#endif
}
