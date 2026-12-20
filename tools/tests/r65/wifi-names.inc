// SPDX-License-Identifier: BSD-2-Clause-Patent
// Include after the existing r61 22G100 scan fixture, in place of its main().
int main() {
    constexpr uint64_t sec = 1000000000;
    ScanSet named, one, all, cached(false,true);
    for (auto *s : {&named,&one}) {
        putLittle(s->buffer+16,1,4);
        s->buffer[20]=1;
    }
    one.add(36,0x12);
    Ace6tWifiScanRequest f{};
    Result r{};
    const auto readAll=[&]() {
        unsigned n=0;
        while(!get(r)) assert(++n<=128);
        return n;
    };
    // The SSID copy may fault independently of type and channel copies.
    unsigned widened=0;
    for (unsigned n : {16,20,33}) {
        failAddress=n==33 ? 0 : named.q.data+n;
        putLittle(named.buffer+16,n==33 ? 33 : 1,4);
        int rc=named.submit();
        failAddress=0;
#ifdef R64_CONTROL
        assert(rc==0 && poll(f) && !f.ssidBytes && wmi(f)==26);
        ++widened;
        ace6t_wifi_net_scan_complete(nullptr,0,0);
#else
        assert(rc==(n==33 ? EINVAL : EFAULT) && !poll(f));
#endif
    }
    putLittle(named.buffer+16,1,4);
    clear();
    linked=true; plrLinkSince=now-20*sec;
    assert(!all.submit() && poll(f));
    Ace6tWifiBss init[]={make(5180,1),make(5180,2),make(2437,1)};
    init[2].bssid[5]=3;
    ace6t_wifi_net_scan_complete(init,3,0);
    assert(readAll()==3);
    // The broad answer cannot serve as proof of a directed result.
    assert(!one.submit() && poll(f) && wmi(f)==1);
    ace6t_wifi_net_scan_complete(nullptr,0,0);
    auto stale=readAll();
    assert(!cached.submit() && !poll(f));
#ifdef R64_CONTROL
    assert(stale==1 && readAll()==3);
#else
    assert(!stale && readAll()==2); // other name and same name on other channel
#endif
    const auto hit=[&](){
        auto b=make(5180,1);
        ace6t_wifi_net_scan_complete(&b,1,0);
    };
    const auto start=[&](ScanSet &s){
        assert(!s.submit() && poll(f) && f.ssidBytes==1 && f.ssid[0]==s.buffer[20]);
    };
    start(named); hit();
    const auto heard=now;
    unsigned duplicate=0;
    for (unsigned k=1;k<5;++k) {
        now+=sec;
        const auto before=events;
        assert(!named.submit());
        if (poll(f)) {
            duplicate+=wmi(f);
            hit();
        }
        assert(events==before+1);
#ifdef R64_CONTROL
        assert(readAll()>=1);
#else
        assert(!get(r) && r.timestamp==heard && r.age_ms==1000*k && get(r)==EIO);
#endif
    }
    assert(now-heard==4*sec);
    printf("SSID faults widened=%u stale after directed miss=%u extra channels across 4 repeats=%u\n",
           widened,stale,duplicate);
#ifdef R64_CONTROL
    assert(duplicate==104 && widened==3);
#else
    assert(!duplicate && !widened);
    now+=sec;
    start(named);hit(); // Age is measured from the original observation.
    start(one);hit();   // Narrower mask, then wider.
    start(named);hit();
    named.buffer[20]=2; start(named);
    ace6t_wifi_net_scan_complete(nullptr,0,ETIMEDOUT);
    assert(get(r)==EIO);
    named.buffer[20]=1; start(named); hit();
    ++joinGeneration; start(named); ++joinGeneration; hit(); // stale completion
    start(named);hit();
    joinPending=true; start(named); joinPending=false;
    ace6t_wifi_net_scan_complete(nullptr,0,ECANCELED); start(named); hit();
    clear(); start(named);hit();
    linked=false; start(named); hit();
    power(0);power(1);start(named);
    ace6t_wifi_net_scan_complete(nullptr,0,0);
    assert(!readAll());
    puts("PASS named age, masks, scoped miss, timeout, clear, generation and power");
#endif
}
