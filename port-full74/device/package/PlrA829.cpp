// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrA829.hpp"
#include "Ace6tA829Runtime.h"
#include "PlrDisplay.hpp"
#include <IOKit/IOSubMemoryDescriptor.h>
#include <kern/thread.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>

extern "C" void ace6t_a829_gpu_survey(void);
extern "C" void ace6t_a829_publish(void);
extern "C" bool ace6t_a829_uc_publish(void);
extern "C" void plr_cpu_display_publish_offline(void);
extern "C" void plr_gpu_start(void);
extern "C" void flush_dcache64(addr64_t,unsigned,int);

namespace {
using namespace plr2d;
using plrdisplay::Surface;
enum Stage : unsigned { Off, Initializing, Ready, Failed };
unsigned stage;
bool published;
bool allowImage=true;
Ace6tA829Buffers buffers;
uint64_t outputHandle,commandHandle,stagingHandle;
uint8_t *outBytes,*commandBytes,*stagingBytes;

bool allocateBuffer(size_t len,uint32_t va,unsigned flags,uint64_t &handle,uint8_t *&ptr){
    if(buffers.allocate(len,12,false,&handle) || buffers.map(handle,va,flags))return false;
    auto *bo=buffers.find(handle);
    ptr=static_cast<uint8_t *>(static_cast<IOBufferMemoryDescriptor *>(bo->memory)->getBytesNoCopy());
    return ptr!=nullptr;
}
void worker(void *,wait_result_t) {
    ace6t_a829_gpu_survey();
    bool ready=published && ace6t_a829_runtime_ready() &&
        allocateBuffer(4096,cmd,ArmSmmu4KRead,commandHandle,commandBytes) &&
        allocateBuffer(maxOutput,result,ArmSmmu4KRead|ArmSmmu4KWrite,outputHandle,outBytes);
    if(!ready)buffers.releaseAll();
    unsigned uc=0;
    PE_parse_boot_argn("plr-a829-uc",&uc,sizeof(uc));
    if(uc==1) {
        const bool ucOk=ready && ace6t_a829_uc_publish();
        if(!ucOk)plr_cpu_display_publish_offline();
        IOLog("PLR A829 init draw=%u ready=%u uc=%u\n",unsigned(published),unsigned(ready),unsigned(ucOk));
    } else {
        IOLog("PLR A829 init draw=%u ready=%u\n",unsigned(published),unsigned(ready));
    }
    __atomic_store_n(&stage,ready?Ready:Failed,__ATOMIC_RELEASE);
    thread_terminate(current_thread());
}
bool importSource(IOMemoryDescriptor *owner,const Surface &s,uint64_t &handle,Input &input) {
    // The original descriptor may include the rest of the final page. Never
    // extend a mapping past that allocation, even for a read-only GPU view.
    const size_t length=page(s.bytes);
    input=selectInput(unsigned(s.stride),owner->getLength(),allowImage);
    if(input!=Input::Staged) {
        auto *sub=IOSubMemoryDescriptor::withSubRange(owner,0,length,
            IOOptionBits(kIODirectionOut)|IOOptionBits(kIOMemoryThreadSafe));
        if(sub && !buffers.adopt(sub,true,&handle)) {
            if(!buffers.map(handle,source,ArmSmmu4KRead))return true;
            buffers.release(handle);
            handle=0;
        }
    }
    // This buffer is private and used only under the scanout lease. A
    // distinct fixed VA keeps it mapped across frames and source changes.
    input=Input::Staged;
    if(!stagingBytes) {
        if(!allocateBuffer(page(srcPitch*srcH),bounce,ArmSmmu4KRead,stagingHandle,stagingBytes)){
            __atomic_store_n(&stage,Failed,__ATOMIC_RELEASE);
            IOLog("PLR A829 fallback staging allocation\n");
            return false;
        }
    }
    for(unsigned y=0;y<srcH;y++)
        memcpy(stagingBytes+y*srcPitch,reinterpret_cast<const void *>(s.base+y*s.stride),srcW*4);
    handle=stagingHandle;
    return true;
}
}

extern "C" void ace6t_a829_publish(void) {
    // Called only after both board draws actually finished and matched.
    published=true;
}
extern "C" void plr_gpu_start(void) {
    unsigned enabled=0,initial=Off;
    PE_parse_boot_argn("plr-a829",&enabled,sizeof(enabled));
    if(enabled!=1 || !__atomic_compare_exchange_n(&stage,&initial,Initializing,false,
        __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))return;
    thread_t th;
    if(kernel_thread_start(worker,nullptr,&th)==KERN_SUCCESS)thread_deallocate(th);
    else {
        __atomic_store_n(&stage,Failed,__ATOMIC_RELEASE);
        IOLog("PLR A829 worker unavailable\n");
    }
}

// Called with the same exclusive lease as the CPU renderer. The GPU sees a
// private output, never the panel. A lost context keeps its BOs through reset.
bool plr_gpu_scale(IOMemoryDescriptor *owner,Surface dst,Surface src,plrdisplay::PresentTiming &timing) {
    using plrdisplay::PresentPath;
    timing.path=PresentPath::NotReady;
    if(__atomic_load_n(&stage,__ATOMIC_ACQUIRE)!=Ready)return false;
    timing.path=PresentPath::BadSurface;
    if(!owner ||
        !plrdisplay::valid(src,srcW,srcH) || !plrdisplay::layoutFor(dst.width,dst.height) ||
        !plrdisplay::valid(dst,dst.width,dst.height))return false;
    uint64_t handle=0;
    Input input=Input::Staged;
    const uint64_t begin=mach_absolute_time();
    const bool imported=importSource(owner,src,handle,input);
    const unsigned stride=input==Input::Staged ? srcPitch : unsigned(src.stride);
    const uint64_t mapped=mach_absolute_time();
    timing.import=mapped-begin;
    if(!imported) {
        timing.path=PresentPath::Import;
        return false;
    }
    Packet packet{};
    bool lost=false;
    IOReturn rc=kIOReturnBadArgument;
    timing.path=PresentPath::Packet;
    if(packet.build(dst.width,dst.height,stride,input)) {
        const Ace6tA829Ib ib{cmd,packet.used*4};
        memcpy(commandBytes,packet.word,ib.bytes);
        __asm__ volatile("dsb sy" ::: "memory");
        const uint64_t built=mach_absolute_time();
        timing.build=built-mapped;
        timing.path=PresentPath::Submit;
        // The synchronous runtime owns syncTables, the queue and fence wait.
        // Its global cost record mixes clients and cannot time this frame.
        rc=ace6t_a829_runtime_submit(&buffers,&ib,1,&lost);
    }
    const uint64_t complete=mach_absolute_time();
    if(timing.path==PresentPath::Packet)timing.build=complete-mapped;
    else timing.submit=complete-mapped-timing.build;
    if(!lost && input!=Input::Staged) {
        buffers.unmap(handle);
        buffers.release(handle);
        timing.release=mach_absolute_time()-complete;
    }
    if(lost || rc) {
        __atomic_store_n(&stage,Failed,__ATOMIC_RELEASE);
        IOLog("PLR A829 fallback rc=%x lost=%u stride=%u\n",unsigned(rc),unsigned(lost),stride);
        return false;
    }
    Surface scaled{uintptr_t(outBytes),size_t(pitch(dst.width))*dst.height,
                   pitch(dst.width),dst.width,dst.height};
    static unsigned done,seen;
    const unsigned bit=1u<<unsigned(input);
    // Verify each input mode once on first use instead of re-reading 81x9
    // pixels on every frame (saves ~1.66 ms/frame and avoids false permanent
    // downgrades to CPU memcpy on dynamic content).
    if(!(seen&bit)) {
        timing.checked=true;
        const uint64_t checkStart=mach_absolute_time();
        const bool matches=plrdisplay::checkScaled(scaled,src);
        timing.check=mach_absolute_time()-checkStart;
        if(!matches) {
            timing.path=PresentPath::Mismatch;
            if(input==Input::ImageBuffer)allowImage=false;
            else __atomic_store_n(&stage,Failed,__ATOMIC_RELEASE);
            IOLog("PLR A829 fallback pixel mismatch input=%u row=%u\n",unsigned(input),unsigned(src.stride));
            return false;
        }
    }
    timing.path=input==Input::Staged ? PresentPath::Staged :
                input==Input::ImageBuffer ? PresentPath::Image : PresentPath::Texture;
    const uint64_t copyStart=mach_absolute_time();
    timing.burst=plrdisplay::copyScaled(dst,scaled,timing.combine);
    timing.storeEnd=mach_absolute_time();
    timing.store=timing.storeEnd-copyStart;
    ++done;
    if(!(seen&bit) || done==16 || done==64 || done==512) {
        uint64_t prep=0,submit=0,verify=0,store=0;
        __asm__ volatile("dsb sy" ::: "memory");
        absolutetime_to_nanoseconds(mach_absolute_time()-copyStart,&store);
        absolutetime_to_nanoseconds(mapped-begin,&prep);
        absolutetime_to_nanoseconds(complete-mapped,&submit);
        absolutetime_to_nanoseconds(copyStart-complete,&verify);
        IOLog("PLR A829 frame=%u completed stride=%u staged=%u input=%u row=%u dst=%u map_us=%llu submit_us=%llu verify_us=%llu store_us=%llu\n",
              done,stride,unsigned(input==Input::Staged),unsigned(input),unsigned(src.stride),unsigned(dst.stride),
              prep/1000,submit/1000,verify/1000,store/1000);
        if(done==1){
            auto *bo=buffers.find(outputHandle);
            IOByteCount bytes=0;
            const auto pa=bo?bo->memory->getPhysicalSegment(0,&bytes,kIOMemoryMapperNone):0;
            if(pa && bytes)IOLog("PLR A829 result row=%u wimg0=%x\n",unsigned(scaled.stride),
                pmap_cache_attributes(ppnum_t(pa>>12)));
        }
        seen|=bit;
    }
    return true;
}
