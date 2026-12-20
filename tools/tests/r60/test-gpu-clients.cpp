// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrGpuClients.hpp"
#include "PlrSwipe.hpp"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <thread>
using namespace plrgpu;
int main() {
    assert(classify("")==Other && classify("iconservicesagen")==Other);
    assert(classify("iconservicesagent")==Icon && classify("iconservicesagentX")==Other);
    for (unsigned i=0;i<RoleCount;++i) assert(classify(label(Role(i)))==Role(i));
    assert(stage(NativeAdrenoMethodSubmit)==Submit && stage(NativeAdrenoMethodWaitFence)==WaitFence);
    ThreadRecord record{};
    record.event=63; record.value[0]=0x100000002ULL;
    for (unsigned r=1;r<4;++r) {
        record.value[1]=r;
        assert(validThread(record,Compositor));
        assert(!validThread(record,Shell) && !validThread(record,Other));
    }
    record.value[1]=4; assert(!validThread(record,Compositor));
    record.value[1]=1; record.value[11]=1; assert(!validThread(record,Compositor));
    record.value[11]=0; record.pid=100; assert(!validThread(record,Compositor));
    record.pid=0; record.event=65; assert(!validThread(record,Compositor));
    Observer o;
    Totals t{};
    assert(!o.record(Icon,OtherFailure,true,false,t));
    assert(!o.record(RoleCount,Query,false,false,t));
    assert(o.record(Icon,Submit,false,true,t) && !t.ok && !t.failed && t.timeout==1);
    assert(o.record(Icon,Submit,false,false,t) && t.failed==1 && t.timeout==1);
    assert(o.record(Settings,Submit,true,false,t) && t.ok==1 && !t.timeout && !t.failed);
    std::thread threads[8];
    std::atomic<unsigned> samples{};
    for(auto &w:threads) w=std::thread([&]{
        for(unsigned i=0;i<16384;++i) {
            Totals row{};
            if(o.record(Icon,Submit,true,false,row)){
                assert(row.failed==1 && row.timeout==1);
                samples++;
            }
        }
    });
    for(auto &w:threads)w.join();
    assert(samples==22);
    plrdisplay::HidHistory ring{};
    ring.push(9000,1);
    ring.push(12000,2);
    const auto captured=ring.before(10000);
    for (unsigned k=0;k<256;++k) ring.push(13000+k,2);
    Interval held{10000,11000,22000,captured.ticks,captured.sequence};
    TraceLimit check;
    unsigned reason=0;
    assert(check.take(Compositor,Submit,held,false,reason) && reason==2 && held.hid==1);
    assert(held.hidAt==9000 && !ring.before(10000).sequence);
    TraceLimit budget;
    Interval i{10000000000ULL,10000000001ULL,10000000004ULL,0,0};
    unsigned why=6;
    assert(!budget.take(Compositor,Query,i,false,why));
    assert(!budget.take(Other,Submit,i,false,why));
    assert(budget.take(Compositor,Submit,i,false,why) && why==0);
    assert(!budget.take(Compositor,Submit,i,false,why));
    i.hid=1;i.hidAt=i.start+1;
    assert(!budget.take(Compositor,Submit,i,false,why) && !i.hid);
    i.hid=2;i.hidAt=i.start-1000;
    assert(budget.take(Compositor,Submit,i,false,why) && why==1 && i.hid==2);
    i.acquired=i.start+2000; i.end=i.acquired;
    assert(budget.take(Compositor,Submit,i,false,why) && why==2);
    assert(budget.take(Compositor,Submit,i,true,why) && why==3);
    assert(budget.take(Compositor,WaitFence,i,false,why) && why==2);
    i.end=i.start; assert(!budget.take(Icon,WaitFence,i,false,why));
    puts("PASS role identity, 120-byte thread ABI, 131072 concurrent operations, fence outcomes and timing limits");
}
