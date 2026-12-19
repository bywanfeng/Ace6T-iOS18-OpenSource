// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrScanout.hpp"
#include "NativeLegacyRequest.h"
#include "OriginalLegacyFramebufferABI.h"
#include "PlrCallers.hpp"
#include <IOKit/IOLib.h>
#include <IOKit/IOUserClient.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <pexpert/pexpert.h>

// CPU-only GopFramebuffer board hooks. Counters contain no pointers, user
// surface content or process identifiers. A completed CPU copy is distinct
// from an original-family queue retirement or a software refresh timer.
namespace {
struct DisplayCounters {
    uint64_t attempts,accepted,rejected,submitted,failed,retired;
    uint64_t clients,opened,registered,pmEvents,vsyncEvents,unsupportedGpu;
    uint32_t lastReject,lastTransfer,lastFormat,lastPlanes,lastHz,lastPm,lastClient;
    uint32_t panelWidth,panelHeight,dt,pitch,owner=0xffffffffu,clientResult;
    uint32_t rejectedWidth,rejectedHeight,firstReject;
} metrics{};
void count(uint64_t &v){__atomic_fetch_add(&v,1,__ATOMIC_RELAXED);}
void note(uint32_t &slot,uint32_t value){__atomic_store_n(&slot,value,__ATOMIC_RELAXED);}
}
extern "C" void plr_display_tree(unsigned value){note(metrics.dt,value);}
extern "C" void plr_display_pitch(unsigned value){note(metrics.pitch,value);}
extern "C" void plr_display_owner(unsigned value){note(metrics.owner,value);}
extern "C" unsigned plr_queue_progress(unsigned *submitted,unsigned *failed) {
    *submitted=unsigned(__atomic_load_n(&metrics.submitted,__ATOMIC_RELAXED));
    *failed=unsigned(__atomic_load_n(&metrics.failed,__ATOMIC_RELAXED));
    return unsigned(__atomic_load_n(&metrics.retired,__ATOMIC_RELAXED));
}
extern "C" void plr_display_sample(unsigned sec) {
    // Software refresh callbacks, not acknowledgements from the panel.
#define PULSE(member) unsigned(__atomic_load_n(&metrics.member,__ATOMIC_RELAXED))
    printf("PLR panel T%u try=%u accepted=%u rejected=%u pm=%u/%x vsync=%u\n",
           sec,PULSE(attempts),PULSE(accepted),PULSE(rejected),PULSE(pmEvents),
           PULSE(lastPm),PULSE(vsyncEvents));
#undef PULSE
}
extern "C" void plr_display_summary(void) {
    // Lock-free so the same snapshot can be printed after MACH Reboot.
#define R(member) __atomic_load_n(&metrics.member,__ATOMIC_RELAXED)
    printf("PLR FB dt=%u owner=%x pitch=%u reg=%llu open=%llu/%llu rc=%x\n",
           R(dt),R(owner),R(pitch),R(registered),R(opened),R(clients),R(clientResult));
    printf("  swap=%llu ok=%llu cpu=%llu retire=%llu fail=%llu rc=%x\n",
           R(attempts),R(accepted),R(submitted),R(retired),R(failed),R(lastTransfer));
    if(R(rejected))printf("  reject=%llu why=%u/%u last=%ux%u fmt=%x planes=%u\n",
           R(rejected),R(firstReject),R(lastReject),R(rejectedWidth),R(rejectedHeight),R(lastFormat),R(lastPlanes));
#undef R
}
extern "C" bool native_legacy_gop_mapping_observed(IOService *display,IOMemoryMap *map,uint32_t w,uint32_t h) {
    if(!display || !map || !plrdisplay::layoutFor(w,h))return false;
    auto *active=plrpanel::copyActiveScanout(display->getProvider());
    const bool valid=active && active==map;
    OSSafeReleaseNULL(active);
    if(valid) {
        note(metrics.panelWidth,w);
        note(metrics.panelHeight,h);
        IOLog("PLR110 display: active firmware scanout %ux%u\n",w,h);
    }
    return valid;
}
extern "C" void native_legacy_registration_observed(IOService *display) {
    if(display && !display->isInactive()) {
        count(metrics.registered);
        IOLog("PLR110 display: registered legacy framebuffer\n");
    }
}
extern "C" void native_legacy_client_enter(task_t,uint32_t type) {
    count(metrics.clients);note(metrics.lastClient,type);
}
extern "C" void native_legacy_client_observed(IOReturn status,IOUserClient *client) {
    note(metrics.clientResult,uint32_t(status));
    if(!status && client && !__atomic_fetch_add(&metrics.opened,1,__ATOMIC_RELAXED))
        plr_display_summary();
}
extern "C" void native_legacy_pm_observed(unsigned,IOReturn status,unsigned long) {
    count(metrics.pmEvents);note(metrics.lastPm,uint32_t(status));
}
extern "C" void native_legacy_vsync_observed(unsigned,unsigned hz) {
    count(metrics.vsyncEvents);note(metrics.lastHz,hz);
}
extern "C" void native_legacy_swap_validation_observed(bool accepted,unsigned reason,const void *request,const void *) {
    count(metrics.attempts);
    if(accepted)count(metrics.accepted);
    else {
        note(metrics.lastReject,reason);
        const auto n=__atomic_fetch_add(&metrics.rejected,1,__ATOMIC_RELAXED);
        // reason 2 precedes IOSurface decoding. Record the actual packed
        // layer request, without logging a pointer or holding it after return.
        if(reason==2 && request && n<16){
            auto *r=static_cast<const uint8_t *>(request);
            auto word=[r](unsigned offset){uint32_t v;memcpy(&v,r+offset,4);return v;};
            constexpr unsigned m=kRequestMasks,o=kRequestOptions,d=kRequestDims;
            unsigned slots=0;
            for(unsigned i=0;i<4;++i){
                uintptr_t entry;
                memcpy(&entry,r+kRequestSurfaces+i*sizeof(entry),sizeof(entry));
                if(entry)slots|=1u<<i;
            }
            const bool blank=!slots && !(word(o)|word(o+4)|word(o+8)) &&
                word(d)==plrdisplay::geometry.viewW && word(d+4)==plrdisplay::geometry.viewH &&
                native_legacy_blank_state(word(m),word(m+4),word(m+8));
            IOLog("PLR swap slots=%x masks=%x/%x/%x dims=%ux%u opts=%x/%x/%x blank=%u\n",
                  slots,word(m),word(m+4),word(m+8),word(d),word(d+4),
                  word(o),word(o+4),word(o+8),unsigned(blank));
        }
        if(!n){
            note(metrics.firstReject,reason);
            plr_display_summary();
        }
    }
}
extern "C" void native_legacy_surface_rejected(uint64_t w,uint64_t h,uint32_t format,uint32_t planes,
                                                uint64_t stride,uint64_t allocation,uint64_t descriptor) {
    static unsigned seen;
    if(!__atomic_exchange_n(&seen,1u,__ATOMIC_RELAXED))
        IOLog("PLR first rejected surface %llux%llu fmt=%x planes=%u stride=%llu alloc=%llu descriptor=%llu\n",
              w,h,format,planes,stride,allocation,descriptor);
    note(metrics.rejectedWidth,uint32_t(w));note(metrics.rejectedHeight,uint32_t(h));
    note(metrics.lastFormat,format);note(metrics.lastPlanes,planes);
}
extern "C" void native_legacy_gpu_fallback_observed(int) {count(metrics.unsupportedGpu);}
extern "C" void native_legacy_transfer_observed(IOReturn status,const void *,uint64_t bytes) {
    note(metrics.lastTransfer,uint32_t(status));
    if(status==kIOReturnSuccess && bytes==uint64_t(plrdisplay::geometry.viewW)*plrdisplay::geometry.viewH*4) {
        if(!__atomic_fetch_add(&metrics.submitted,1,__ATOMIC_RELAXED))
            IOLog("PLR110 display: first successful CPU copy, %llu bytes\n",bytes);
    } else count(metrics.failed);
}
extern "C" void native_legacy_retirement_observed(IOService *) {
    if(!__atomic_fetch_add(&metrics.retired,1,__ATOMIC_RELAXED))
        IOLog("PLR110 display: first original-family queue retirement\n");
}
// The upstream interface declares these unclassified leaves noreturn. Never
// claim success. The driver is unqualified for activation until characterized.
extern "C" __attribute__((noreturn)) void native_legacy_backend_guard(unsigned slot,void *,void *) {
    panic("PLR110 display: unclassified original framebuffer method %u",slot);
}

extern "C" OSObject *native_legacy_surface_create(OSObject *,void *,OSDictionary *);
extern "C" IOReturn native_legacy_surface_allocate(OSObject *);
extern "C" IOMemoryDescriptor *native_legacy_surface_descriptor(OSObject *);
extern "C" uint64_t native_legacy_surface_width(OSObject *),native_legacy_surface_height(OSObject *);
extern "C" uint64_t native_legacy_surface_stride(OSObject *),native_legacy_surface_allocation(OSObject *);
extern "C" uint32_t native_legacy_surface_format(OSObject *),native_legacy_surface_planes(OSObject *);
extern "C" OSObject *native_legacy_default_surface_create(OSObject *root,uint32_t w,uint32_t h) {
    if(!root || w!=plrdisplay::geometry.viewW || h!=plrdisplay::geometry.viewH)return nullptr;
    const uint64_t stride=(uint64_t(w)*4+127)&~uint64_t(127);
    const uint64_t bytes=(stride*h+4095)&~uint64_t(4095);
    auto *props=OSDictionary::withCapacity(6);
    if(!props)return nullptr;
    const char *keys[]={"IOSurfaceWidth","IOSurfaceHeight","IOSurfaceBytesPerRow",
                        "IOSurfaceBytesPerElement","IOSurfacePixelFormat","IOSurfaceAllocSize"};
    const uint64_t values[]={w,h,stride,4,plrpanel::bgra,bytes};
    bool ok=true;
    for(unsigned i=0;i<6 && ok;i++) {
        auto *n=OSNumber::withNumber(values[i],64);
        ok=n && props->setObject(keys[i],n);
        OSSafeReleaseNULL(n);
    }
    auto *surface=ok?native_legacy_surface_create(root,nullptr,props):nullptr;
    props->release();
    if(!surface)return nullptr;
    if(surface->metaCast("IOSurface") && native_legacy_surface_allocate(surface)==kIOReturnSuccess) {
        auto *d=native_legacy_surface_descriptor(surface);
        uint64_t used=native_legacy_surface_allocation(surface);
        if(d && d->metaCast("IOMemoryDescriptor") && used>=stride*h && d->getLength()>=used &&
           native_legacy_surface_width(surface)==w && native_legacy_surface_height(surface)==h &&
           native_legacy_surface_stride(surface)==stride && native_legacy_surface_format(surface)==plrpanel::bgra &&
           !native_legacy_surface_planes(surface))return surface;
    }
    surface->release();
    return nullptr;
}
