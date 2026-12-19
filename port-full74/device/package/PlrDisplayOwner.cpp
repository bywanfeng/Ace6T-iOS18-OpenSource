// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrDisplayOwner.hpp"
#include "PlrCallers.hpp"
#include "PlrDpu.hpp"
#include <kern/clock.h>
#include <IOKit/IOLib.h>
#include <libkern/c++/OSArray.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include <pexpert/arm64/boot.h>

extern "C" void plr_display_owner(unsigned);
extern "C" int plr_gop_wcomb;
extern "C" void plr_display_summary(void);
namespace {
using plrdisplayowner::Resource;
using plrdisplayowner::Mode;
IOService *exclusive;
bool sameConsole(const Mode &m) {
    PE_Video video{};
    const boot_args *args=static_cast<const boot_args *>(PE_state.bootArgs);
    return args && !PE_current_console(&video) && m.pixelFormat==plrpanel::bgra &&
        (m.cache==kIOMapInhibitCache || m.cache==kIOMapWriteCombineCache) &&
        video.v_display==1 && !video.v_rotate && video.v_depth==32 &&
        args->Video.v_display==1 && args->Video.v_depth==32 &&
        m.width==video.v_width && m.height==video.v_height &&
        m.physical==video.v_baseAddr && m.stride==video.v_rowBytes &&
        m.width==args->Video.v_width && m.height==args->Video.v_height &&
        m.physical==args->Video.v_baseAddr && m.stride==args->Video.v_rowBytes &&
        plrdisplay::layoutFor(m.width,m.height) && m.stride<=65536 &&
        plrdisplay::valid({m.physical,m.bytes,m.stride,m.width,m.height},m.width,m.height);
}
bool exact(IODeviceMemory *d,const Mode &m) {
    if(!d || d->getLength()!=m.bytes)return false;
    IOByteCount span=0;
    return d->getPhysicalSegment(0,&span,kIOMemoryMapperNone)==m.physical && span>=m.bytes;
}
bool enabled() {
    unsigned value=0;
    return PE_parse_boot_argn("plr-gop-owner",&value,sizeof(value)) && value==1;
}
// Gunyah requires a single non-writeback load with a valid syndrome.
__attribute__((noinline)) uint32_t readMdss(uintptr_t at) {
    uint32_t value;
    __asm__ volatile("ldr %w0, [%1]":"=r"(value):"r"(at):"memory");
    return value;
}
}

bool plrdisplayowner::consoleMatches(const Mode &mode) {
    return sameConsole(mode);
}

class PlrDisplayOwner final : public IOService {
    OSDeclareDefaultStructors(PlrDisplayOwner)
    Resource board{};
    IODeviceMemory *range=nullptr;
    IOMemoryMap *map=nullptr;
    IOMemoryMap *mdss=nullptr;
    uint32_t activeDsi=0,completed=0;
    void samplePanel() {
        // Only after a successful, synchronous firmware GOP frame. There
        // is no blocking wait, register write or latch acknowledgement.
        const unsigned n=++completed;
        if(n!=1 && n!=16 && n!=65 && n!=129 && ((n-1)&511u))return;
        if(n==1 && board.mode.physical==0xfc800000 && board.mode.stride==5088){
            auto *rangeMdss=IODeviceMemory::withRange(plrdpu::base,plrdpu::span);
            if(rangeMdss){
                mdss=rangeMdss->map(kIOMapAnywhere|kIOMapInhibitCache|kIOMapReadOnly);
                rangeMdss->release();
            }
            if(mdss && (!mdss->getVirtualAddress() || mdss->getLength()!=plrdpu::span ||
                        mdss->getPhysicalAddress()!=plrdpu::base ||
                        !(mdss->getMapOptions()&kIOMapReadOnly)))OSSafeReleaseNULL(mdss);
        }
        const uintptr_t base=mdss?mdss->getVirtualAddress():0;
        auto read=[base](unsigned off){return readMdss(base+off);};
        if(n==1 && mdss){
            const auto r=plrdpu::inspect(read);
            activeDsi=r.interfaces&6u;
            IOLog("PLR DPU rev=%x intf=%x gop_stride=%u\n",r.revision,r.interfaces,unsigned(board.mode.stride));
            for(unsigned i=0;i<4;++i){
                const auto &p=r.vig[i];
                if(p.size && p.stride)
                    IOLog("PLR DPU vig=%u addr=%x stride=%u size=%ux%u xy=%x\n",
                          i,p.address,p.stride,p.size&65535,p.size>>16,p.xy);
            }
        }
        uint64_t now=0;
        const auto counts=plrdpu::counters(read,activeDsi);
        absolutetime_to_nanoseconds(mach_absolute_time(),&now);
        IOLog("PLR scan F%u us=%llu active=%u intf1=%u intf2=%u\n",
              n,now/1000,activeDsi,counts.one,counts.two);
    }
    IOService *node=nullptr,*display=nullptr;
    IOService *holder=nullptr;
    IOLock *lifecycle=nullptr;
    unsigned dying=0;
    bool opened=false,reserved=false,paused=false,bootGop=false;
    uint64_t last=0,ticket=0;
    OSObject *reading=nullptr;
    bool live() {
        return !__atomic_load_n(&dying,__ATOMIC_ACQUIRE) && !isInactive();
    }
    bool current() {
        if(bootGop) {
            auto *rs=IOService::getResourceService();
            return live() && rs && getProvider()==rs && !rs->getProperty(plrdisplayowner::resource) &&
                __atomic_load_n(&exclusive,__ATOMIC_ACQUIRE)==this &&
                getDeviceMemoryWithIndex(0)==range && range && sameConsole(board.mode);
        }
        return live() && opened && reserved && board.owner && !board.owner->isInactive() &&
            board.owner->getDeviceMemoryWithIndex(0)==range && board.owner->isOpen(this) &&
            sameConsole(board.mode) && board.active(board.owner,this);
    }
    static bool acquire(IOService *obj,IOService *client,IOMemoryMap *mapping) {
        auto *self=OSDynamicCast(PlrDisplayOwner,obj);
        if(!self || !client || !client->metaCast("PlrScanout") || client->getProvider()!=self ||
            self->holder || (!self->paused && !self->bootGop) || self->map!=mapping || !self->current())return false;
        self->holder=client;
        return true;
    }
    static bool active(IOService *obj,IOService *client,IOMemoryMap *mapping) {
        auto *self=OSDynamicCast(PlrDisplayOwner,obj);
        return self && client && self->holder==client && self->map==mapping &&
            (self->paused || self->bootGop) && self->current();
    }
    static void relinquish(IOService *obj,IOService *client) {
        auto *self=OSDynamicCast(PlrDisplayOwner,obj);
        if(!self || self->holder!=client)return;
        self->holder=nullptr;
        self->restore();
    }
    static bool lockSurface(IOService *obj,IOService *client,OSObject *surface) {
        auto *self=OSDynamicCast(PlrDisplayOwner,obj);
        if(!self || self->holder!=client || !self->current() || !surface ||
            !surface->metaCast("IOSurface") || self->ticket || self->reading)return false;
        auto &r=self->board;
        uint64_t n=r.acquireRead(r.owner,surface);
        if(!n)return false;
        if(n<=self->last || !self->current()) {
            r.releaseRead(r.owner,surface,n,kIOReturnNotReady);
            return false;
        }
        self->reading=surface;
        self->ticket=n;
        self->last=n;
        return true;
    }
    static IOReturn unlockSurface(IOService *obj,IOService *client,OSObject *surface,IOReturn result) {
        auto *self=OSDynamicCast(PlrDisplayOwner,obj);
        if(!self || self->holder!=client || self->reading!=surface || !self->ticket)return kIOReturnNotReady;
        auto &r=self->board;
        const uint64_t n=self->ticket;
        if(result==kIOReturnSuccess)
            result=self->current()?r.refresh(r.owner,self->map,n):kIOReturnNotReady;
        // A bounded hardware wait can overlap stop() or loss of ownership.
        // Drop a late success before handing the ticket back to the producer.
        if(result==kIOReturnSuccess && !self->current())result=kIOReturnNotReady;
        self->reading=nullptr;
        self->ticket=0;
        r.releaseRead(r.owner,surface,n,result);
        return result;
    }
    void restore() {
        if(paused) {
            PE_initialize_console(nullptr,kPEEnableScreen);
            paused=false;
        }
    }
    // Reuse the firmware aperture where XNU console changes were visible
    // on the device. This path owns CPU stores only. No DPU transaction,
    // vblank or GPU fence is acknowledged. The controller path above keeps
    // its separate read/refresh/ticket contract.
    static bool beginCpuCopy(IOService *obj, IOService *client, OSObject *surface) {
        auto *s=OSDynamicCast(PlrDisplayOwner,obj);
        if(!s || !s->bootGop || s->holder!=client || s->reading ||
           !surface || !surface->metaCast("IOSurface") || !s->current())return false;
        // Called only on the IOMobileFramebuffer work loop for the validated
        // single pending CPU layer, before returning it to the producer.
        // Keep text output until there is actually something to display.
        if(!s->paused) {
            if(PE_initialize_console(nullptr,kPEDisableScreen)!=0)return false;
            s->paused=true;
        }
        if(!s->current()){s->restore();return false;}
        surface->retain();
        s->reading=surface;
        return true;
    }
    static IOReturn endCpuCopy(IOService *obj,IOService *client,OSObject *surface,IOReturn status) {
        auto *s=OSDynamicCast(PlrDisplayOwner,obj);
        if(!s || !s->bootGop || !surface || s->reading!=surface)return kIOReturnNotReady;
        if(s->holder!=client || !s->current())status=kIOReturnNotReady;
        if(status==kIOReturnSuccess)s->samplePanel();
        s->reading=nullptr;
        surface->release();
        if(status!=kIOReturnSuccess)s->restore();
        return status;
    }
    IOReturn launchBootGop() {
        // Match only the exact C.11 window observed after ExitBootServices.
        // Use the same cache attributes as XNU initialize_screen().
        const uint32_t cache=plr_gop_wcomb?kIOMapWriteCombineCache:kIOMapInhibitCache;
        board.mode={0xfc800000ULL,5088ULL*2800,5088,1272,2800,plrpanel::bgra,cache};
        if(!sameConsole(board.mode))return kIOReturnNotReady;
        range=IODeviceMemory::withRange(board.mode.physical,board.mode.bytes);
        if(!exact(range,board.mode))return kIOReturnBadArgument;
        auto *ranges=OSArray::withCapacity(1);
        if(!ranges)return kIOReturnNoMemory;
        const bool placed=ranges->setObject(range);
        if(placed)setDeviceMemory(ranges);
        ranges->release();
        if(!placed || !current())return kIOReturnNotReady;
        map=mapDeviceMemoryWithIndex(0,cache);
        if(!map || map->getMemoryDescriptor()!=range || !current() ||
           (map->getMapOptions()&kIOMapCacheMask)!=cache)return kIOReturnNotReady;
        plrpanel::ScanLease lease{this,range,map,acquire,active,relinquish,beginCpuCopy,endCpuCopy};
        return plrpanel::startLegacy(lease,&node,&display);
    }
    void drop() {
        // Caller holds lifecycle and the child has drained all submissions.
        OSSafeReleaseNULL(display);
        OSSafeReleaseNULL(node);
        OSSafeReleaseNULL(mdss);
        activeDsi=completed=0;
        OSSafeReleaseNULL(map);
        OSSafeReleaseNULL(range);
        restore();
        if(reserved) {board.relinquish(board.owner,this);reserved=false;}
        if(opened) {board.owner->close(this);opened=false;}
        OSSafeReleaseNULL(board.owner);
        board={};
        IOService *expected=this;
        __atomic_compare_exchange_n(&exclusive,&expected,static_cast<IOService *>(nullptr),
                                    false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    }
    IOReturn launch(IOService *source) {
        if(!live() || !source || source==this || source!=getProvider() || source->isInactive())
            return kIOReturnNotReady;
        IOService *idle=nullptr;
        if(!__atomic_compare_exchange_n(&exclusive,&idle,static_cast<IOService *>(this),
            false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))return kIOReturnBusy;
        if(bootGop)return launchBootGop();
        source->retain();
        board.owner=source;
        opened=source->open(this);
        if(!opened)return kIOReturnNotOpen;
        Resource offered{};
        auto status=source->callPlatformFunction(plrdisplayowner::query,false,this,&offered,nullptr,nullptr);
        if(status!=kIOReturnSuccess)return status;
        if(offered.owner!=source || !offered.acquire || !offered.active || !offered.relinquish ||
            !offered.acquireRead || !offered.refresh || !offered.releaseRead || !sameConsole(offered.mode))return kIOReturnBadArgument;
        board=offered;
        if(!live() || source->isInactive() || !source->isOpen(this))return kIOReturnNotOpen;
        reserved=board.acquire(source,this);
        if(!reserved)return kIOReturnNotReady;
        auto *d=source->getDeviceMemoryWithIndex(0);
        if(!exact(d,board.mode))return kIOReturnBadArgument;
        d->retain();
        range=d;
        if(!current())return kIOReturnNotReady;
        // XNU's kPEDisableScreen saves the current console and pauses both the
        // text and progress paths. Pair it exactly once with kPEEnableScreen.
        if(PE_initialize_console(nullptr,kPEDisableScreen)!=0)return kIOReturnNotReady;
        paused=true;
        if(!current())return kIOReturnNotReady;
        map=source->mapDeviceMemoryWithIndex(0,board.mode.cache);
        if(!map || map->getMemoryDescriptor()!=range || !current())return kIOReturnNotReady;
        plrpanel::ScanLease lease{this,range,map,acquire,active,relinquish,lockSurface,unlockSurface};
        return plrpanel::startLegacy(lease,&node,&display);
    }
    void run() {
        // Keep the controller -> publisher -> owner -> scanout termination order.
        auto *source=getProvider();
        IOLockLock(lifecycle);
        const auto status=launch(source);
        plr_display_owner(unsigned(status));
        if(status!=kIOReturnSuccess)drop();
        IOLockUnlock(lifecycle);
        plr_display_summary();
    }
    static void worker(void *arg,wait_result_t) {
        auto *self=static_cast<PlrDisplayOwner *>(arg);
        self->run();
        self->release();
        thread_terminate(current_thread());
    }
public:
    bool start(IOService *provider) override {
        auto *resources=IOService::getResourceService();
        if(!enabled() || !provider || !resources || !resources->getProperty("IOBSD"))return false;
        bootGop=provider==resources;
        if(bootGop) {
            unsigned mode=0;
            if(!PE_parse_boot_argn("plr-boot-gop",&mode,sizeof(mode)) || mode!=1 ||
               resources->getProperty(plrdisplayowner::resource))return false;
        } else if(!provider->metaCast("PlrGopPublisher") ||
                  resources->getProperty(plrdisplayowner::resource)!=provider)return false;
        if(!IOService::start(provider))return false;
        lifecycle=IOLockAlloc();
        if(!lifecycle){IOService::stop(provider);return false;}
        retain();
        thread_t t=THREAD_NULL;
        if(kernel_thread_start(worker,this,&t)!=KERN_SUCCESS){
            release();
            IOService::stop(provider);
            return false;
        }
        thread_deallocate(t);
        return true;
    }
    void stop(IOService *provider) override {
        __atomic_store_n(&dying,1u,__ATOMIC_RELEASE);
        IOLockLock(lifecycle);
        // Inactive may be observable before a child finishes draining.
        // Revoke now and wait for the synchronous copy and read release.
        if(node)plrpanel::quiesceScanout(node);
        if(node && !node->isInactive())node->terminate(kIOServiceSynchronous);
        drop();
        IOLockUnlock(lifecycle);
        IOService::stop(provider);
    }
    void free() override {
        if(lifecycle)IOLockFree(lifecycle);
        IOService::free();
    }
};
OSDefineMetaClassAndStructors(PlrDisplayOwner,IOService)
