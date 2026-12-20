// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host fixture. The driver prefix is copied from the tested staged translation
// unit. No HFI packets, MMIO, simulated GPU success or fake fence retirement.
#include <atomic>
#include <cassert>
#include <chrono>
#include <future>
#include <mutex>
#include <thread>
static thread_local bool ownsGate;
static std::mutex globalGate;
static std::mutex *runtimeGate=&globalGate;
static std::atomic<uint64_t> fakeTicks{995000000};
static uint64_t mach_absolute_time(){return ++fakeTicks;}
static void IOLockLock(std::mutex *m) { m->lock(); assert(!ownsGate); ownsGate=true; }
static void IOLockUnlock(std::mutex *m) { assert(ownsGate); ownsGate=false; m->unlock(); }
static bool runtimeLost=false;
static bool ace6t_a829_runtime_ready(){assert(ownsGate);return !runtimeLost;}
static constexpr int kIOReturnNotReady=16;
static uint64_t blocked=0;
static unsigned scans, inside;
static std::promise<void> pausing, released;
static void probeRun(uint64_t pa,uint64_t offset){
    if (blocked!=pa) return;
    ++scans;
    if(ownsGate)++inside;
    if(!offset){
        pausing.set_value();
        assert(released.get_future().wait_for(std::chrono::seconds(5))==std::future_status::ready);
    }
}
#include "DisplayFixture.inc"
struct { unsigned tableBuilds,tableHits; } runtimeCosts;
static ArmSmmu4KRange *runtimeGlobals=nullptr;
static size_t runtimeGlobalCount=0;
static thread_local bool changed;
static thread_local uint64_t tail,total;
static IOReturn prepare(Ace6tA829Buffers *buffers,bool *lost) {
    *lost=false;
    #include "submit-prefix.inc"
    (void)pages;
    assert((tablePhysical!=0)==(status==0));
    changed=tableChanged;
    assert(ownsGate);
    if (arena) arena->release();
    #include "submit-timing.inc"
    tail=costs[9];total=costs[10];
    IOLockUnlock(runtimeGate);
    return status;
}
static uint64_t attach(Ace6tA829Buffers &b,uint64_t pa,uint64_t len,bool presenter=true,uint64_t va=source){
    uint64_t h=0;
    assert(!b.adopt(new IOMemoryDescriptor(pa,len,1),true,&h));
    assert(!b.map(h,va,ArmSmmu4KRead));
    select(b.find(h),presenter);
    return h;
}
static void contention(){
    Ace6tA829Buffers screen, render;
    constexpr uint64_t hot=0x180000000;
    auto h=attach(screen,hot,bytes);
    auto q=attach(render,0x1c0000000,4096,false);
    bool lost=false;
    assert(!prepare(&render,&lost)&&!lost&&changed);
    blocked=hot;
    auto worker=std::thread([&]{
        bool fault=false;
        assert(!prepare(&screen,&fault)&&!fault&&changed);
    });
    assert(pausing.get_future().wait_for(std::chrono::seconds(5))==std::future_status::ready);
    const bool otherCanEnter=runtimeGate->try_lock();
    if(otherCanEnter){
        runtimeGate->unlock();
        assert(!prepare(&render,&lost)&&!lost&&!changed);
        assert(render.find(q)->inTable && !screen.find(h)->inTable);
    }
    released.set_value();
    worker.join();
    if(!otherCanEnter)assert(!prepare(&render,&lost)&&!lost&&!changed);
    assert(scans==pages && screen.find(h)->segmentCount==pages);
    assert(inside==(SPLIT?0:pages) && otherCanEnter==bool(SPLIT));
    assert(!prepare(&screen,&lost)&&!changed&&scans==pages);
    printf("fragmented_pages=%u under_global_gate=%u independent_submit_prefix_before_release=%d\n",scans,inside,otherCanEnter);
    blocked=0;
    screen.releaseAll();
    render.releaseAll();
    cleanState();
}
static void failuresAndRetry(){
    Ace6tA829Buffers b;
    bool lost=false;
    auto h=attach(b,0x180000000,bytes);
    failAllocation=pages*sizeof(ArmSmmu4KRange);
    const auto hits=runtimeCosts.tableHits;
    assert(prepare(&b,&lost)==kIOReturnNoMemory && !lost && !changed);
    assert(b.find(h)->pendingMap && !b.find(h)->inTable && !b.find(h)->segments);
    assert((tail>total)==!bool(SPLIT));
    assert(runtimeCosts.tableHits-hits==(SPLIT?0:1));
    printf("segment_oom_spurious_hit=%u error_tail_gt_elapsed=%d\n",runtimeCosts.tableHits-hits,tail>total);
    assert(!prepare(&b,&lost)&&changed);
    assert(!prepare(&b,&lost)&&!changed);
    b.unmap(h);
    assert(!b.release(h));
    auto bad=attach(b,1,4096);
    for(int i=0;i<2;i++)assert(prepare(&b,&lost)==kIOReturnBadArgument&&!lost&&!changed);
    b.unmap(bad);
    assert(!b.release(bad));
    assert(!prepare(&b,&lost)&&changed); // previous unmap is still pending
    assert(!prepare(&b,&lost)&&!changed);
    h=attach(b,0x1d0000000,4096,false);
    runtimeLost=true; // another client failed while waiting
    assert(prepare(&b,&lost)==kIOReturnNotReady&&lost);
    assert(!b.find(h)->inTable && b.find(h)->pendingMap && b.find(h)->memory->wired);
    assert(b.release(h)==kIOReturnBusy);
    b.releaseAll(); // end of simulated teardown
    runtimeLost=false;
    cleanState();
}
static void lossDuringPrepare(){
#if SPLIT
    // The other client loses the runtime while this client is walking the
    // pinned descriptor. The decisive check must still be under runtimeGate.
    Ace6tA829Buffers b;
    auto h=attach(b,0x1b0000000,4096,false);
    bool lost=false;
    runtimeGate=nullptr;
    assert(prepare(&b,&lost)==kIOReturnNotReady && !lost && !b.find(h)->segments);
    runtimeGate=&globalGate;
    pausing=std::promise<void>{};
    released=std::promise<void>{};
    blocked=0x1b0000000;
    IOLockLock(runtimeGate);
    auto other=std::thread([&]{
        assert(prepare(&b,&lost)==kIOReturnNotReady && lost);
    });
    assert(pausing.get_future().wait_for(std::chrono::seconds(5))==std::future_status::ready);
    runtimeLost=true;
    released.set_value();
    IOLockUnlock(runtimeGate);
    other.join();
    assert(b.find(h)->segments && b.find(h)->pendingMap && !b.find(h)->inTable);
    assert(b.find(h)->memory->wired && b.release(h)==kIOReturnBusy);
    blocked=0;
    runtimeLost=false;
    b.releaseAll();
    cleanState();
    puts("PASS missing gate and runtime loss during segment walk without table publication");
#endif
}
static void multi(){
    Ace6tA829Buffers b;
    bool lost=false;
    auto a=attach(b,0x110000000,4096,false);
    auto d=attach(b,0x120000000,8192,false,source+8192);
    failAllocation=sizeof(ArmSmmu4KRange);
    assert(prepare(&b,&lost)==kIOReturnNoMemory&&!lost);
    assert(!b.find(a)->inTable && !b.find(d)->inTable && b.find(a)->pendingMap && b.find(d)->pendingMap);
    assert(!prepare(&b,&lost)&&changed);
    assert(b.find(a)->inTable&&b.find(d)->inTable);
    auto *old=b.find(d)->segments;
    assert(!prepare(&b,&lost)&&!changed&&old==b.find(d)->segments);
    b.unmap(d);assert(!b.release(d));
    auto n=attach(b,0x135000000,8192,false,source+8192);
    assert(!prepare(&b,&lost)&&changed);
    assert(b.find(n)->segments[0].physical==0x135000000 && !b.find(d));
    b.releaseAll();
    cleanState();
}
int main(){
    contention();
    lossDuringPrepare();
    failuresAndRetry();
    multi();
    puts("PASS pending, retry, lost, dirty, cache reuse, VA reuse, independent clients");
}
