// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-only. The FIFOs are private RAM. No MMIO, actual RPC, firmware or device.
#include "PlrAudioDiagnostic.hpp"
#include "QcomGlink.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
using namespace plraudio;

static void testHeap()
{
    Diagnostic d;
    constexpr uint64_t size = 3ULL << 20, top = 1ULL << 32;
    uint64_t range[2] = {0, size};
    d.inspect(false, false, nullptr, 0);
    assert(d.heap == NoMap);
    d.inspect(true, false, nullptr, 0);
    assert(d.heap == NoProperty);
    d.inspect(true, true, nullptr, 16);
    assert(d.heap == BadEncoding);
    for (unsigned n=0; n<33; ++n) {
        if (n==16) continue;
        d.inspect(true, true, range, n);
        assert(d.heap==BadEncoding);
    }
    auto check = [&](uint64_t base, uint64_t bytes, Heap expected, unsigned aligned) {
        uint64_t pair[] = {base, bytes};
        unsigned char storage[17];
        memcpy(storage+1, pair, sizeof(pair));
        d.inspect(true, true, storage+1, sizeof(pair));
        assert(d.heap==expected && d.pool4m==aligned);
    };
    check(0,0,ZeroAddress,0);
    check(0,size,ZeroAddress,0);
    check(0x80000000,0,BadSize,0);
    check(0x80000000,size-1,BadSize,0);
    check(0x80000000,size+1,BadSize,0);
    check(0x80000000,12ULL<<20,BadSize,0);
    check(0x80000000,size,Valid,1);
    check(0x80001000,size,Valid,0);
    check(0x80000001,size,Unaligned,0);
    check(top-size,size,Valid,0);
    check(top-size+4096,size,NotDma32,0);
    check(top,size,NotDma32,0);
    check(UINT64_MAX-4095,size,NotDma32,0);
    d.rpc = Up;
    assert(d.result()==ERANGE);
    d.inspect(true,true,range,16);
    assert(d.result()==EINVAL);
    d.inspect(true,false,nullptr,0);
    assert(d.result()==ENOENT);
}

static void testStatus()
{
    Diagnostic d;
    d.prepare(ECONNABORTED,true,true,true);
    assert(d.rpc==ApmFailed && d.result()==ECONNABORTED);
    d.prepare(0,false,true,false);
    assert(d.rpc==NotRequested && d.result()==ENOTSUP);
    d.prepare(0,true,false,false);
    assert(d.rpc==Ineligible && d.result()==ENOTSUP);
    d.prepare(0,true,true,false);
    assert(d.rpc==NoSlot && d.result()==ENOSPC);
    d.wait([] {return 0;}, [] {assert(false); return Up;}, [] {assert(false);});
    assert(!d.polls && !d.waitMs);
    d.prepare(0,true,true,true);
    assert(d.rpc==Pending && d.result()==EINPROGRESS);
    d.wait([] {return 10;}, [] {return Pending;}, [] {});
    assert(d.polls==600 && d.waitMs==0 && d.rpc==Timeout && d.result()==ETIMEDOUT);
    uint64_t now=0;
    d.prepare(0,true,true,true);
    d.wait([&] {return now;}, [] {return Pending;}, [&] {now+=50;});
    assert(d.polls==61 && d.waitMs==3000 && d.rpc==Timeout);
    d.prepare(0,true,true,true);
    d.wait([&] {return now;}, [&] {now+=1ULL<<36; return Broken;}, [] {assert(false);});
    assert(d.polls==1 && d.waitMs==UINT32_MAX && d.result()==EPIPE);
}

static void testPassiveChannel()
{
    QcomGlink host{}, dsp{};
    QcomGlinkClient passive{};
    uint32_t a=0,b=0,c=0,d=0;
    uint8_t tx[2048]{},rx[2048]{},left[512]{},right[512]{};
    QcomGlinkFifo forward{&a,&b,tx,sizeof(tx)},reverse{&c,&d,rx,sizeof(rx)};
    qcom_glink_init(&host,forward,reverse,nullptr,nullptr);
    qcom_glink_init(&dsp,reverse,forward,nullptr,nullptr);
    const char *name="fastrpcglink-apps-dsp";
    auto *local=qcom_glink_channel(&host,name,128,4,left,&passive,nullptr,0);
    assert(local && !local->initiator);
    for (unsigned i=0;i<8;++i) {
        qcom_glink_poll(&host);
        qcom_glink_poll(&dsp);
    }
    assert(host.version_agreed && local->open_sent == 2 && !local->up);
    auto *peer=qcom_glink_channel(&dsp,name,128,4,right,&passive,nullptr,1);
    assert(peer);
    unsigned now=0;
    Diagnostic obs;
    uint64_t descriptor[]={0x80000000ULL,3ULL<<20};
    obs.inspect(true,true,descriptor,sizeof(descriptor));
    obs.prepare(0,true,true,true);
    obs.wait([&]{return now;}, [&]{
        if(now>=25) assert(qcom_glink_poll(&dsp)>=0);
        assert(qcom_glink_poll(&host)>=0);
        return host.broken ? Broken : local->up ? Up : Pending;
    }, [&]{now+=5;});
    assert(obs.rpc==Up && obs.polls>=6 && obs.waitMs>=25 && obs.waitMs<100);
    assert(!host.rx_data && !dsp.rx_data && !host.broken && !dsp.broken);
    assert(obs.heap==Valid && obs.result()==ENOTSUP);
    printf("PASS audio diagnostic, passive GLINK pair, wait_ms=%u polls=%u data=0 blocked=%d\n",
           obs.waitMs,obs.polls,obs.result());
}
int main()
{
    testHeap();
    testStatus();
    testPassiveChannel();
}
