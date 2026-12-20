// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host synchronization and an injected copyout fault around the staged driver
// functions. No device, scan, credentials, network or socket APIs are used.
#include <cassert>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <future>
#include <mutex>
#include <thread>
#include <sys/types.h>
#include "Ace6tWifiNet.h"
#include "WifiScanResult.h"

#define IFNAMSIZ 16
#ifndef __APPLE__
using user_addr_t = uintptr_t;
#endif
using Result = sheng_wifi_scan_result;
constexpr unsigned kScanEvent = 10;
std::mutex gate;
auto *lock = &gate;
thread_local bool held;
void IOLockLock(std::mutex *m) { assert(!held); m->lock(); held = true; }
void IOLockUnlock(std::mutex *m) { assert(held); held = false; m->unlock(); }
void postEvent(unsigned code) { assert(!held && code == kScanEvent); }
void postSignalEvent(int32_t) { assert(!held); }
template<class... T> void IOLog(const char *, T...) {}
uint64_t mach_absolute_time() { return 5000000; }
uint64_t mach_continuous_time() { return 8000000; }
void absolutetime_to_nanoseconds(uint64_t t, uint64_t *out) { *out=t; }
uint32_t resultsRead, scansCompleted, lastScanError;
uint32_t plrScanShort, plrScanPrefix, plrScanStale, plrScanBusy;
unsigned cacheCount, cursor;
bool online=true, radioOn=true, linked, scanRunning;
Ace6tWifiBss cache[kAce6tWifiMaxBss], connectedBss;

struct Pause {
    std::promise<void> entered, resume;
    void wait() {
        assert(entered.get_future().wait_for(std::chrono::seconds(3))==std::future_status::ready);
    }
};
thread_local Pause *pauseAtCopy;
thread_local int copyError;
thread_local size_t copied;
int copyout(const void *from, user_addr_t to, size_t n) {
    assert(!held && n && n<=sizeof(Result));
    if (pauseAtCopy) {
        pauseAtCopy->entered.set_value();
        assert(pauseAtCopy->resume.get_future().wait_for(std::chrono::seconds(3))==std::future_status::ready);
    }
    if (copyError) return copyError;
    memcpy(reinterpret_cast<void *>(to),from,n);
    copied=n;
    return 0;
}

#include "scan-generated.inc"

static_assert(sizeof(Request)==40 && sizeof(Result)==0x8e8);
constexpr unsigned wire = 0x8d8;
static_assert(wire==plrScanReplyBytes);
Ace6tWifiBss entry(unsigned id) {
    Ace6tWifiBss b{};
    b.ssidBytes=id ? 1 : 0;
    b.ssid[0]=static_cast<uint8_t>(id);
    b.frequency=2412;
    b.ieBytes=sizeof(b.ies);
    memset(b.ies,1,sizeof(b.ies));
    return b;
}
void refresh(unsigned first, unsigned second) {
    Ace6tWifiBss entries[] = {entry(first),entry(second)};
    ace6t_wifi_net_scan_complete(entries,2,0);
    assert(!lastScanError && cacheCount==2 && cursor==0);
}
int fetch(Result &result, unsigned bytes=wire, int fault=0, Pause *pause=nullptr, bool current=false) {
    memset(&result,0xa5,sizeof(result));
    Request request{};
    request.length=bytes;
    request.data=reinterpret_cast<user_addr_t>(&result);
    pauseAtCopy=pause;
    copyError=fault;
    copied=0;
    const int status=readScanResult(request,current);
    assert(!held);
    if (!status) {
        assert(copied==(bytes<sizeof(Result) ? bytes : sizeof(Result)));
        if (copied<sizeof(Result)) assert(reinterpret_cast<uint8_t *>(&result)[copied]==0xa5);
    }
    return status;
}
int main() {
    Result a{},b{},c{};
    refresh(1,2);
    Request invalid{};
    invalid.length=wire;
    assert(readScanResult(invalid)==EINVAL && fetch(a,0)==EINVAL);
    assert(fetch(a,wire,EFAULT)==EFAULT && !cursor && !resultsRead);
    for (unsigned bytes : {1u,0x60u,0x61u,0x8cu,0x8du,1164u,wire-1}) {
        assert(!fetch(a,bytes) && cursor==0 && !resultsRead);
    }
    assert(plrScanShort==4 && plrScanPrefix==3);
    assert(!fetch(a) && a.ssid[0]==1 && cursor==1 && resultsRead==1);
    assert(a.timestamp && a.elements_length==1024);
    assert(!fetch(b,UINT32_MAX) && b.ssid[0]==2 && cursor==2 && resultsRead==2);
    assert(fetch(c)==EIO && cursor==0);

    // A is in copyout. B commits first, then A faults. The retry must get A
    // and the next call must report end, without replaying B.
    Pause pending;
    std::thread first([&]{assert(fetch(a,wire,EFAULT,&pending)==EFAULT);});
    pending.wait();
    assert(!fetch(b) && b.ssid[0]==2 && cursor==0);
    assert(fetch(c)==EAGAIN && plrScanBusy==1 && !cursor);
    pending.resume.set_value();
    first.join();
    assert(!fetch(a) && a.ssid[0]==1 && cursor==2 && resultsRead==4);
    assert(fetch(c)==EIO && !cursor);

    // Old completions, successful or faulted, cannot invalidate the reservation
    // for the same index in the new survey, or change its successful read count.
    for (int fault : {0,EFAULT}) {
        const auto reads=resultsRead, stale=plrScanStale;
        refresh(3,4);
        Pause old, fresh;
        std::thread oldReader([&]{assert(fetch(a,wire,fault,&old)==fault);});
        old.wait();
        refresh(5,6);
        std::thread newReader([&]{assert(!fetch(b,wire,0,&fresh));});
        fresh.wait();
        old.resume.set_value();
        oldReader.join();
        assert(plrScanStale==stale+1 && resultsRead==reads && !cursor);
        assert(!fetch(c) && c.ssid[0]==6 && !cursor);
        assert(fetch(c)==EAGAIN);
        fresh.resume.set_value();
        newReader.join();
        assert(b.ssid[0]==5 && resultsRead==reads+2 && cursor==2);
        assert(fetch(c)==EIO);
    }

    // Explicit reset with the same cache contents still starts a new generation.
    Pause cacheReset;
    std::thread cached([&]{assert(!fetch(a,wire,0,&cacheReset));});
    cacheReset.wait();
    IOLockLock(lock);
    plrScanResetLocked(cacheCount);
    IOLockUnlock(lock);
    assert(!fetch(b) && b.ssid[0]==5 && cursor==1);
    cacheReset.resume.set_value();
    cached.join();
    assert(cursor==1 && !fetch(c) && c.ssid[0]==6);

    const auto reads=resultsRead;
    refresh(0,8);
    assert(!fetch(a) && !a.ssid_length && cursor==1 && resultsRead==reads);
    assert(fetch(c,wire,0,nullptr,true)==ENOENT);
    linked=true;
    connectedBss=entry(9);
    assert(!fetch(c,wire,0,nullptr,true) && c.ssid[0]==9);
    assert(fetch(c,wire,EFAULT,nullptr,true)==EFAULT && cursor==1 && resultsRead==reads);
    assert(!fetch(b,sizeof(Result)) && b.ssid[0]==8 && resultsRead==reads+1);
    linked=false;
    const auto generation=plrScanGeneration;
    ace6t_wifi_net_scan_complete(nullptr,1,0);
    assert(lastScanError==EINVAL && plrScanGeneration==generation);
    ace6t_wifi_net_scan_complete(cache,kAce6tWifiMaxBss+1,0);
    assert(lastScanError==EINVAL && plrScanGeneration==generation);
    ace6t_wifi_net_scan_complete(nullptr,0,0);
    assert(!lastScanError && !cacheCount && fetch(a)==EIO);
    refresh(1,2);
    cache[0].ssidBytes=33;
    assert(fetch(c)==EINVAL && !cursor);

    Ace6tWifiBss full[kAce6tWifiMaxBss]{};
    for (unsigned i=0;i<kAce6tWifiMaxBss;i++) full[i]=entry(i+1);
    ace6t_wifi_net_scan_complete(full,kAce6tWifiMaxBss,0);
    for (unsigned i=0;i<kAce6tWifiMaxBss;i++) {
        assert(fetch(a,wire,EFAULT)==EFAULT && cursor==i);
        assert(!fetch(a) && a.ssid[0]==i+1);
    }
    assert(fetch(a)==EIO && !cursor);
}
