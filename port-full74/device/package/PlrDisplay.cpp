// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <vm/memory_types.h>
static_assert(VM_WIMG_RT==(VM_WIMG_WCOMB|VM_MEM_RT),"22G100 PLR normal noncached RT mapping required");
#include <pexpert/pexpert.h>
#include <pexpert/arm64/boot.h>
#include "PlrDisplay.hpp"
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
}
extern "C" volatile uint32_t native_legacy_retired_frames = 0;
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
    PE_Video v{};
    if(!scan || !canvas || !console(v) || scan->getPhysicalAddress()!=v.v_baseAddr ||
       scan->getLength()!=v.v_height*v.v_rowBytes || scan->getMemoryDescriptor()==canvas ||
       stride<4*geometry.viewW || stride>65536 || (stride&3) ||
       canvas->getLength()!=stride*geometry.viewH)return kIOReturnBadArgument;
    unsigned idle=0;
    if(!__atomic_compare_exchange_n(&drawing,&idle,1u,false,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED))return kIOReturnBusy;
    // Inherit the IOSurface memory type. A forced write-back alias of a
    // write-combined surface can expose stale lines to the A829.
    const uint64_t start=mach_absolute_time();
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
            scaled=plr_gpu_scale(allocation,a,b);
            status=(scaled || render(a,b))?kIOReturnSuccess:kIOReturnBadArgument;
        }else status=kIOReturnBadArgument;
        // The scanout lease is still exclusive. Never write to the IOSurface.
        if(status==kIOReturnSuccess)plr_frame_overlay();
        __asm__ volatile("dsb sy" ::: "memory");
        finish=mach_absolute_time();
        src->release();
    }
    const unsigned frame=status==kIOReturnSuccess?__atomic_add_fetch(&posted,1u,__ATOMIC_RELEASE):0;
    if(frame)__atomic_add_fetch(&native_legacy_retired_frames,1u,__ATOMIC_RELEASE);
    __atomic_store_n(&drawing,0u,__ATOMIC_RELEASE);
    if(frame && (frame==1 || frame==16 || frame==64 || frame==128 || frame==512 || !(frame&2047u))){
        uint64_t prep=0,copy=0,total=0,sync=0;
        absolutetime_to_nanoseconds(ready-checked,&sync);
        absolutetime_to_nanoseconds(ready-start,&prep);
        absolutetime_to_nanoseconds(finish-ready,&copy);
        absolutetime_to_nanoseconds(mach_absolute_time()-start,&total);
        if(frame==1 || frame==128)plr_smp_report();
        IOLog("PLR copy F%u src=%x dst=%x prep_us=%llu copy_us=%llu total_us=%llu a829=%u wimg=%x sync_us=%llu\n",
              frame,mode,unsigned(scan->getMapOptions()&kIOMapCacheMask),prep/1000,copy/1000,total/1000,unsigned(scaled),firstWimg,sync/1000);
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
