// SPDX-License-Identifier: BSD-2-Clause-Patent
// Actual ioctl, worker, WMI request, cache and completion functions.
int main() {
    constexpr uint64_t sec=1000000000;
    ScanSet one, all, other(true);
    one.add(36,0x12); other.add(6,0x0a);
    Ace6tWifiScanRequest f{};
    Result result{};
    linked=true;
    plrLinkSince=now-20*sec; // after DHCP settle interval
    const auto request=[&](ScanSet &q) { assert(!q.submit()); return poll(f); };
    const auto hit=[&](unsigned freq,unsigned name) {
        auto row=make(freq,name);
        ace6t_wifi_net_scan_complete(&row,1,0);
    };
    assert(request(one) && wmi(f,5180)==1);
    hit(5180,1);
    const auto heard=now;
    unsigned extra=0;
    for (unsigned i=1;i<=4;++i) {
        now+=sec;
        const auto before=events;
        if (request(one)) { extra+=wmi(f,5180); hit(5180,1); }
        assert(events==before+1 && !get(result) && get(result)==EIO);
#ifndef R65_CONTROL
        assert(result.timestamp==heard && result.age_ms==i*1000);
#endif
    }
    assert(now==heard+4*sec);
    now+=sec;
    assert(request(one)); // exact expiry
    ++joinGeneration;
    hit(5180,7);
    const bool stale=!get(result);
    printf("single-channel extra WMI requests=%u stale completion exposed=%u\n",extra,unsigned(stale));
#ifdef R65_CONTROL
    assert(extra==4 && stale && result.ssid[0]==7);
#else
    assert(!extra && !stale && lastScanError==ECANCELED);
    assert(request(one)); hit(5180,3);
    assert(request(other) && wmi(f,2437)==1); hit(2437,4);
    assert(!request(one) && !get(result) && result.ssid[0]==3 && get(result)==EIO);
    assert(request(all) && wmi(f)==26); // never infer a full sweep
    hit(5180,5);
    assert(!request(one));
    ++joinGeneration;
    assert(request(one)); hit(5180,5);
    ++plrLinkSince;
    assert(request(one)); hit(5180,6);
    now+=5*sec;
    assert(request(one)); ace6t_wifi_net_scan_complete(nullptr,0,0);
    assert(get(result)==EIO && request(one));
    ace6t_wifi_net_scan_complete(nullptr,0,ETIMEDOUT);
    assert(request(one)); hit(5180,2);
    clear(); assert(request(one)); hit(5180,1);
    linked=false; assert(request(one)); hit(5180,4);
    assert(request(one)); ace6t_wifi_net_scan_complete(nullptr,0,0);
    puts("PASS per-channel names and ages, exact expiry, broad mask, generation, link, miss, timeout, clear");
#endif
}
