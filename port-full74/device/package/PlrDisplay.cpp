// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <vm/memory_types.h>
static_assert(VM_WIMG_RT==(VM_WIMG_WCOMB|VM_MEM_RT),"22G100 PLR normal noncached RT mapping required");
#include <pexpert/pexpert.h>
#include <pexpert/arm64/boot.h>
#include "PlrDisplay.hpp"
#include "PlrSwipe.hpp"
#include "PlrCadence.hpp"
extern "C" unsigned pmap_cache_attributes(ppnum_t);
extern "C" void flush_dcache64(addr64_t,unsigned,int);
namespace {
using namespace plrdisplay;
bool console(PE_Video &v){
    const auto *args=static_cast<const boot_args *>(PE_state.bootArgs);
    if(!args || PE_current_console(&v) || !v.v_display || v.v_rotate || v.v_depth!=32 ||
       !layoutFor(v.v_width,v.v_height) ||
       v.v_baseAddr!=args->Video.v_baseAddr || v.v_rowBytes!=args->Video.v_rowBytes ||
       args->Video.v_width!=v.v_width || args->Video.v_height!=v.v_height ||
       args->Video.v_depth!=32 || v.v_rowBytes>65536)return false;
    return valid({v.v_baseAddr,v.v_rowBytes*v.v_height,v.v_rowBytes,unsigned(v.v_width),unsigned(v.v_height)},
                 unsigned(v.v_width),unsigned(v.v_height));
}
unsigned drawing,posted;
unsigned attempts,rejected;
PresentSampler sampler{};
HidHistory hidHistory{};
PostedFrame lastPost{};
SwipeWindow swipeWindow{};
GapTotals gapTotals{};
GapPoll gapPoll{};
Cadence cadence{};
unsigned updatingWindow;
uint64_t previousStart;

uint64_t absoluteUs(uint64_t ticks) {
    uint64_t ns=0;
    absolutetime_to_nanoseconds(ticks,&ns);
    return ns/1000;
}
void reportGap(const GapEvent &e) {
    IOLog("PLR gap v1 f=%u hid=%u kind=%u phase=%u input_us=%llu retire_us=%llu gap_us=%llu age_us=%llu\n",
          e.frame,e.sequence,e.kind,e.phase,e.input,e.retire,e.gap,e.age);
}
unsigned micros(uint64_t ticks) {
    uint64_t ns=0;
    absolutetime_to_nanoseconds(ticks,&ns);
    return presentUs(ns);
}
void reportPresent(unsigned number,IOReturn status,unsigned gap,unsigned prep,
                   const PresentTiming &t,unsigned finish,unsigned total) {
    IOLog("PLR present v1 n=%u result=%u path=%u gap_us=%u prepare_us=%u import_us=%u build_us=%u "
          "submit_us=%u release_us=%u check_us=%u store_us=%u finish_us=%u total_us=%u checked=%u\n",
          number,unsigned(status),unsigned(t.path),gap,presentStageUs(prep),presentStageUs(micros(t.import)),
          presentStageUs(micros(t.build)),presentStageUs(micros(t.submit)),presentStageUs(micros(t.release)),
          presentStageUs(micros(t.check)),presentStageUs(micros(t.store)),presentStageUs(finish),total,unsigned(t.checked));
}
IOReturn rejectedPresent(unsigned number,IOReturn status) {
    // There is no scanout lease here. Never touch the current writer's state.
    if(presentRare(__atomic_add_fetch(&rejected,1u,__ATOMIC_RELAXED)))
        reportPresent(number,status,0,0,PresentTiming{},0,0);
    return status;
}
}
extern "C" volatile uint32_t native_legacy_retired_frames = 0;
extern "C" void plr_hid_accepted(unsigned phase) {
    hidHistory.push(mach_absolute_time(),phase,gapTotals.latest());
}
extern "C" unsigned plr_last_hid(uint64_t cutoff,uint64_t *us) {
    const auto mark=hidHistory.before(cutoff);
    if(us)*us=absoluteUs(mark.ticks);
    return mark.sequence;
}
extern "C" unsigned plr_swipe_token(void) {
    return __atomic_load_n(&posted,__ATOMIC_ACQUIRE);
}
// Single periodic UI sampler, independent of display progress. Pending is
// time since an accepted HID report without a newer software retirement.
// It cannot tell whether the UI intended to animate or redraw.
extern "C" void plr_swipe_poll(uint64_t ticks) {
    using namespace plrdisplay;
    const uint64_t now=absoluteUs(ticks);
    const bool due=gapPoll.due(now);
    unsigned frame=0;
    uint64_t prior=0;
    GapBins bins[3]{};
    if(!gapTotals.snapshot(frame,prior,due?bins:nullptr) || prior>ticks)return;
    const auto first=hidHistory.before(ticks).earliestAfter(prior);
    GapEvent event{};
    if(first.sequence && prior==gapTotals.latest() &&
       gapPoll.pending(frame,absoluteUs(prior),first,absoluteUs(first.ticks),now,event))
        reportGap(event);
    if(!due || !gapPoll.publish(frame,now))return;
    for(unsigned k=0;k<PaceKinds;++k) {
        PaceValues v{};
        if(!cadence.metric[k].read(v) || !v.total)continue;
        const auto &b=v.bins;
        IOLog("PLR pace v1 n=%u kind=%u total=%u sum_us=%llu peak_us=%llu bins=%u,%u,%u,%u,%u,%u,%u,%u\n",
              gapPoll.sample,k,v.total,v.sum,v.peak,b[0],b[1],b[2],b[3],b[4],b[5],b[6],b[7]);
    }
    for(unsigned k=0;k<3;++k) {
        const auto &b=bins[k];
        IOLog("PLR gapstat v1 sample=%u kind=%u total=%u lt17=%u lt34=%u lt50=%u lt100=%u "
              "lt500=%u lt1000=%u lt5000=%u ge5000=%u peak_us=%llu\n",
              gapPoll.sample,k,b.total(),b.bins[0],b.bins[1],b.bins[2],b.bins[3],
              b.bins[4],b.bins[5],b.bins[6],b.bins[7],b.peak);
    }
}
// Called after the real legacy-family completion returns. The preceding HID
// event is a temporal neighbour only. No vblank or causal claim is implied.
extern "C" void plr_swipe_retired(unsigned previous,uint64_t valid,uint64_t confirmed,uint64_t retired) {
    using namespace plrdisplay;
    SwipeFrame row{};
    if(!lastPost.match(previous,valid,confirmed,retired,row))return;
    const auto mark=hidHistory.before(valid);
    row.hid=absoluteUs(mark.ticks);
    row.sequence=mark.sequence;
    row.phase=mark.phase;
    row.valid=absoluteUs(row.valid);
    row.start=absoluteUs(row.start);
    row.post=absoluteUs(row.post);
    row.retire=absoluteUs(row.retire);
    SwipeSample samples[3]{};
    GapEvent event{};
    if(__atomic_exchange_n(&updatingWindow,1u,__ATOMIC_ACQUIRE))return;
    const uint64_t prior=gapTotals.latest();
    unsigned contact=0;
    const auto near=hidHistory.before(retired,&contact);
    const auto first=near.earliestAfter(prior);
    cadence.retire(row.frame,row.valid,row.start,row.retire,contact,near.phase,absoluteUs(near.ticks));
    const bool emit=gapTotals.record(row.frame,retired,row.retire,absoluteUs(prior),
                                     first,absoluteUs(first.ticks),event);
    const unsigned count=swipeWindow.push(row,samples);
    __atomic_store_n(&updatingWindow,0u,__ATOMIC_RELEASE);
    if(emit)reportGap(event);
    for(unsigned i=0;i<count;++i) {
        const auto &s=samples[i].row;
        IOLog("PLR swipe v1 n=%u f=%u hid=%u phase=%u hid_us=%llu valid_us=%llu start_us=%llu "
              "post_us=%llu retire_us=%llu mode=%u\n",s.attempt,s.frame,s.sequence,s.phase,
              s.hid,s.valid,s.start,s.post,s.retire,samples[i].mode);
    }
}
extern "C" void plr_frame_overlay(void);
extern "C" void plr_smp_report(void);
// A busy writer must not hide previously completed copies from the sampler.
extern "C" unsigned plr_frame_progress(unsigned *busy) {
    *busy=__atomic_load_n(&drawing,__ATOMIC_ACQUIRE)==1u;
    return __atomic_load_n(&posted,__ATOMIC_ACQUIRE);
}
// The legacy boot overlay is only active on the single-core profile. Never claim
// the framebuffer here or make a presentation wait for diagnostics.
extern "C" unsigned plr_idle_frame(void) {
    if (__atomic_load_n(&drawing,__ATOMIC_ACQUIRE)) return 0;
    return __atomic_load_n(&posted,__ATOMIC_ACQUIRE);
}
// At final reboot only, take the display if a completed frame replaced
// the text console. A still active frame always wins.
extern "C" bool plr_stop_drawing(void) {
    unsigned idle=0;
    return __atomic_load_n(&posted,__ATOMIC_ACQUIRE) &&
        __atomic_compare_exchange_n(&drawing,&idle,2u,false,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED);
}
bool plr_console_geometry(plrtouch::Layout &out){
    PE_Video v{};
    if(!console(v))return false;
    out=*plrdisplay::layoutFor(v.v_width,v.v_height);
    return true;
}
// Only kernel callers holding the exclusive scanout lease may present.
// The source must remain pinned and immutable until return. No user client.
IOReturn plr_present_frame(IOMemoryMap *scan,IOMemoryDescriptor *canvas,size_t stride,IOMemoryDescriptor *allocation){
    using namespace plrdisplay;
    const unsigned number=__atomic_add_fetch(&attempts,1u,__ATOMIC_RELAXED);
    PE_Video v{};
    if(!scan || !canvas || !console(v) || scan->getPhysicalAddress()!=v.v_baseAddr ||
       scan->getLength()!=v.v_height*v.v_rowBytes || scan->getMemoryDescriptor()==canvas ||
       stride<4*geometry.viewW || stride>65536 || (stride&3) ||
       canvas->getLength()!=stride*geometry.viewH)return rejectedPresent(number,kIOReturnBadArgument);
    unsigned idle=0;
    if(!__atomic_compare_exchange_n(&drawing,&idle,1u,false,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED))
        return rejectedPresent(number,kIOReturnBusy);
    // Inherit the IOSurface memory type. A forced write-back alias of a
    // write-combined surface can expose stale lines to the A829.
    const uint64_t start=mach_absolute_time();
    const uint64_t gapTicks=previousStart && start>=previousStart ? start-previousStart : 0;
    previousStart=start;
    PresentTiming timing{};
    auto *src=canvas->map(kIOMapAnywhere|kIOMapReadOnly);
    uint64_t checked=start,ready=start,finish=start;
    bool noncached=true;
    unsigned firstWimg=0;
    unsigned mode=0;
    bool scaled=false;
    IOReturn status=kIOReturnNoMemory;
    if(src){
        Surface a{scan->getVirtualAddress(),scan->getLength(),v.v_rowBytes,unsigned(v.v_width),unsigned(v.v_height)};
        Surface b{src->getVirtualAddress(),src->getLength(),stride,geometry.viewW,geometry.viewH};
        size_t pos=0;
        while(pos<b.bytes){
            IOByteCount n=0;
            auto pa=canvas->getPhysicalSegment(pos,&n,kIOMemoryMapperNone);
            if(!pa || !n || n>b.bytes-pos || pa>UINT64_MAX-n ||
               (pa<v.v_baseAddr+a.bytes && v.v_baseAddr<pa+n))break;
            // XNU on this target uses 4 KiB pages. Skip the full-frame
            // cache operation only when *every* page is normal noncached.
            for (auto pn=pa>>12; noncached && pn<=((pa+n-1)>>12); ++pn) {
                const unsigned attr=pmap_cache_attributes(ppnum_t(pn))&VM_WIMG_MASK;
                if (!pos && pn==(pa>>12)) firstWimg=attr;
                noncached=attr==VM_WIMG_WCOMB || attr==VM_WIMG_RT;
            }
            pos+=n;
        }
        mode=src->getMapOptions()&kIOMapCacheMask;
        if(pos==b.bytes && valid(b,geometry.viewW,geometry.viewH) && src->getLength()>=b.bytes){
            checked=mach_absolute_time();
            if(!noncached || (mode && mode!=kIOMapWriteCombineCache && mode!=kIOMapRealTimeCache))
                flush_dcache64((addr64_t)b.base,(unsigned)b.bytes,false);
            else
                __asm__ volatile("dsb sy" ::: "memory");
            ready=mach_absolute_time();
            timing.combine=(scan->getMapOptions()&kIOMapCacheMask)==kIOMapWriteCombineCache;
            scaled=plr_gpu_scale(allocation,a,b,timing);
            if(scaled)status=kIOReturnSuccess;
            else {
                const uint64_t cpuStart=mach_absolute_time();
                status=render(a,b)?kIOReturnSuccess:kIOReturnBadArgument;
                timing.storeEnd=mach_absolute_time();
                timing.store=timing.storeEnd-cpuStart;
            }
        }else status=kIOReturnBadArgument;
        // The scanout lease is still exclusive. Never write to the IOSurface.
        if(status==kIOReturnSuccess)plr_frame_overlay();
        __asm__ volatile("dsb sy" ::: "memory");
        finish=mach_absolute_time();
        src->release();
    }
    const unsigned frame=status==kIOReturnSuccess?__atomic_add_fetch(&posted,1u,__ATOMIC_RELEASE):0;
    if(frame)__atomic_add_fetch(&native_legacy_retired_frames,1u,__ATOMIC_RELEASE);
    // End at software posting. Queue retirement and physical scanout occur
    // outside this call. Only this lease holder updates the sample counters.
    const uint64_t end=mach_absolute_time();
    if(frame)lastPost.save(number,frame,start,end);
    const unsigned elapsed=micros(end-start),gap=micros(gapTicks);
    if(frame && scaled)cadence.scaled(timing.burst,elapsed,micros(timing.submit),micros(timing.store));
    const bool periodic=presentPeriodic(frame);
    const bool trace=periodic || timing.checked || sampler.extra(timing.path,unsigned(status),elapsed,gap);
    __atomic_store_n(&drawing,0u,__ATOMIC_RELEASE);
    if(periodic){
        uint64_t prep=0,copy=0,total=0,sync=0;
        absolutetime_to_nanoseconds(ready-checked,&sync);
        absolutetime_to_nanoseconds(ready-start,&prep);
        absolutetime_to_nanoseconds(finish-ready,&copy);
        absolutetime_to_nanoseconds(mach_absolute_time()-start,&total);
        if(frame==1 || frame==128)plr_smp_report();
        IOLog("PLR copy F%u src=%x dst=%x prep_us=%llu copy_us=%llu total_us=%llu a829=%u wimg=%x sync_us=%llu\n",
              frame,mode,unsigned(scan->getMapOptions()&kIOMapCacheMask),prep/1000,copy/1000,total/1000,unsigned(scaled),firstWimg,sync/1000);
    }
    if(trace) {
        const unsigned prep=micros((timing.storeEnd ? ready : end)-start);
        const unsigned tail=timing.storeEnd ? micros(end-timing.storeEnd) : 0;
        reportPresent(number,status,gap,prep,timing,tail,elapsed);
    }
    return status;
}
IOReturn plr_blank_frame(IOMemoryMap *scan){
    using namespace plrdisplay;
    PE_Video v{};
    if(!scan || !console(v) || scan->getPhysicalAddress()!=v.v_baseAddr ||
       scan->getLength()!=v.v_height*v.v_rowBytes)return kIOReturnBadArgument;
    unsigned idle=0;
    if(!__atomic_compare_exchange_n(&drawing,&idle,1u,false,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED))return kIOReturnBusy;
    const uintptr_t base=scan->getVirtualAddress();
    for(unsigned y=0;y<v.v_height;y++){
        uintptr_t row=base+y*v.v_rowBytes;
        if(!(row&7u) && !(v.v_width&1u)){
            auto *out=reinterpret_cast<volatile uint64_t *>(row);
            const uint64_t black=0xff000000ff000000ULL;
            for(unsigned i=0;i<v.v_width/2;i++)out[i]=black;
        }else{
            auto *out=reinterpret_cast<volatile uint32_t *>(row);
            for(unsigned x=0;x<v.v_width;x++)out[x]=0xff000000u;
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
    __atomic_add_fetch(&posted,1u,__ATOMIC_RELEASE);
    __atomic_store_n(&drawing,0u,__ATOMIC_RELEASE);
    return kIOReturnSuccess;
}
