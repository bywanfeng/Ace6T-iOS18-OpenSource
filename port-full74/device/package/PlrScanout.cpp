// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrScanout.hpp"
#include "PlrSubmit.hpp"
#include "PlrDisplay.hpp"
#include <IOKit/IOLib.h>
#include <libkern/c++/OSArray.h>
#include <kern/task.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include <pexpert/arm64/boot.h>

namespace plrpanel { bool matchesLockedFrame(OSObject *, const Frame &); }

namespace {
using plrpanel::ScanLease;
bool validTarget(const ScanLease &lease) {
    auto *m = lease.mapping;
    auto *d = lease.range;
    PE_Video v{};
    const auto *boot = static_cast<const boot_args *>(PE_state.bootArgs);
    if (!boot || !m || !d || m->getAddressTask()!=kernel_task ||
        !m->getVirtualAddress() || m->getMemoryDescriptor()!=d ||
        (m->getMapOptions() & kIOMapReadOnly) || PE_current_console(&v) ||
        v.v_display!=1 || v.v_rotate || v.v_depth!=32 ||
        v.v_baseAddr!=boot->Video.v_baseAddr || v.v_width!=boot->Video.v_width ||
        v.v_height!=boot->Video.v_height || v.v_rowBytes!=boot->Video.v_rowBytes ||
        boot->Video.v_depth!=32 || !plrdisplay::layoutFor(v.v_width,v.v_height) ||
        v.v_rowBytes>65536) return false;
    const auto cache=m->getMapOptions() & kIOMapCacheMask;
    if (cache!=kIOMapInhibitCache && cache!=kIOMapWriteCombineCache) return false;
    const auto n=v.v_rowBytes * v.v_height;
    const auto w=unsigned(v.v_width),h=unsigned(v.v_height);
    if (m->getLength()!=n || d->getLength()!=n || m->getPhysicalAddress()!=v.v_baseAddr ||
        !plrdisplay::valid({v.v_baseAddr,n,v.v_rowBytes,w,h},w,h) ||
        !plrdisplay::valid({m->getVirtualAddress(),n,v.v_rowBytes,w,h},w,h)) return false;
    IOByteCount a=0,b=0;
    return d->getPhysicalSegment(0,&a,kIOMemoryMapperNone)==v.v_baseAddr && a>=n &&
           m->getPhysicalSegment(0,&b,kIOMemoryMapperNone)==v.v_baseAddr && b>=n;
}
}

class PlrScanout final : public IOService {
    OSDeclareDefaultStructors(PlrScanout)
    IOLock *gate=nullptr;
    plrpanel::ScanLease lease{};
    unsigned ready=0;
    thread_t writer=nullptr;
    bool acquired=false;
    bool online() {
        return __atomic_load_n(&ready,__ATOMIC_ACQUIRE) && !isInactive() &&
               !lease.resource->isInactive() && getProvider()==lease.resource;
    }
    bool granted() {
        return online() && getDeviceMemoryWithIndex(0)==lease.range && validTarget(lease) &&
               lease.active(lease.resource,this,lease.mapping);
    }
    void revoke() {
        __atomic_store_n(&ready,0u,__ATOMIC_RELEASE);
        if (!gate) return;
        IOLockLock(gate);
        const bool release=acquired;
        acquired=false;
        if (release) lease.end(lease.resource,this);
        IOLockUnlock(gate);
    }
    bool handleOpen(IOService *client, IOOptionBits options, void *arg) override {
        return !options && !arg && online() && client && !client->isInactive() &&
               client->getProvider()==this && client->metaCast("PlrFramePort") &&
               IOService::handleOpen(client,options,arg);
    }
public:
    bool configure(const plrpanel::ScanLease &v) {
        gate=IOLockAlloc();
        if (!gate) return false;
        lease=v;
        lease.resource->retain();
        lease.mapping->retain();
        lease.range->retain();
        auto *ranges=OSArray::withCapacity(1);
        const bool placed=ranges && ranges->setObject(lease.range);
        if (placed) setDeviceMemory(ranges);
        OSSafeReleaseNULL(ranges);
        setName("plr-scanout");
        return placed && getDeviceMemoryWithIndex(0)==lease.range &&
               !strcmp(getName(),"plr-scanout");
    }
    bool start(IOService *parent) override {
        if (!gate || parent!=lease.resource || parent->isInactive() ||
            !IOService::start(parent)) return false;
        acquired=lease.begin(parent,this,lease.mapping);
        if (!acquired || parent->isInactive() || isInactive() || !validTarget(lease) ||
            !lease.active(parent,this,lease.mapping)) {
            revoke();
            IOService::stop(parent);
            return false;
        }
        __atomic_store_n(&ready,1u,__ATOMIC_RELEASE);
        // startLegacy publishes synchronously. Queuing a match here would
        // let its registerService return while that first job is pending.
        return true;
    }
    using IOService::callPlatformFunction;
    IOReturn callPlatformFunction(const char *key,bool wait,void *a,void *b,void *c,void *d) override {
        if (!key) return kIOReturnBadArgument;
        if (strcmp(key,plrpanel::scanGrant))
            return IOService::callPlatformFunction(key,wait,a,b,c,d);
        auto *client=static_cast<IOService *>(a);
        // Only a synchronous callback from this exact in-flight producer can
        // borrow the lease. Taking gate recursively here would deadlock.
        if (wait || c || d || !client || __atomic_load_n(&writer,__ATOMIC_ACQUIRE)!=current_thread() ||
            b!=lease.mapping || !isOpen(client) || !granted()) return kIOReturnNotPermitted;
        return kIOReturnSuccess;
    }
    void drainForStop() { revoke(); }
    IOMemoryMap *copyTarget() {
        if (!gate || !online() || __atomic_load_n(&writer,__ATOMIC_ACQUIRE)==current_thread() ||
            !IOLockTryLock(gate)) return nullptr;
        IOMemoryMap *out=granted()?lease.mapping:nullptr;
        if (out) out->retain();
        IOLockUnlock(gate);
        return out;
    }
    IOReturn send(plrpanel::Frame &frame, OSObject *surface=nullptr, IOMemoryMap *current=nullptr) {
        if (!gate || !online()) return kIOReturnNotReady;
        if (__atomic_load_n(&writer,__ATOMIC_ACQUIRE)==current_thread() ||
            !IOLockTryLock(gate)) return kIOReturnBusy;
        IOReturn result=kIOReturnNotReady;
        __atomic_store_n(&writer,current_thread(),__ATOMIC_RELEASE);
        // Legacy owners require a read lease and controller acknowledgement.
        if (granted() && ((!surface && !lease.cpuComplete) ||
            (surface && lease.mapping==current && lease.cpuReturned && lease.cpuComplete &&
            lease.cpuComplete(lease.resource,this,surface)))) {
            frame.scan=lease.mapping;
            // The display owner's read lease is now held. Re-read all metadata
            // so a changed descriptor cannot be submitted using stale dimensions.
            if (!surface || plrpanel::matchesLockedFrame(surface,frame))
                result=plrpanel::submitCompleted(this,frame);
            else
                result=kIOReturnBadArgument;
            if (surface && lease.cpuReturned)
                result=lease.cpuReturned(lease.resource,this,surface,result);
            frame.scan=nullptr;
        }
        __atomic_store_n(&writer,static_cast<thread_t>(nullptr),__ATOMIC_RELEASE);
        IOLockUnlock(gate);
        return result;
    }
    IOReturn sendBlank(IOMemoryMap *current) {
        if (!gate || !online()) return kIOReturnNotReady;
        if (__atomic_load_n(&writer,__ATOMIC_ACQUIRE)==current_thread() ||
            !IOLockTryLock(gate)) return kIOReturnBusy;
        IOReturn result=kIOReturnNotReady;
        __atomic_store_n(&writer,current_thread(),__ATOMIC_RELEASE);
        if (granted() && lease.mapping==current)
            result=plr_blank_frame(lease.mapping);
        __atomic_store_n(&writer,static_cast<thread_t>(nullptr),__ATOMIC_RELEASE);
        IOLockUnlock(gate);
        return result;
    }
    void stop(IOService *parent) override {
        revoke();
        IOService::stop(parent);
    }
    void free() override {
        revoke();
        OSSafeReleaseNULL(lease.mapping);
        OSSafeReleaseNULL(lease.range);
        OSSafeReleaseNULL(lease.resource);
        if (gate) IOLockFree(gate);
        IOService::free();
    }
};
OSDefineMetaClassAndStructors(PlrScanout, IOService)

namespace plrpanel {
IOReturn createScanout(const ScanLease &lease, IOService **result) {
    if (!result) return kIOReturnBadArgument;
    *result=nullptr;
    if (!lease.resource || !lease.begin || !lease.active || !lease.end ||
        lease.resource->isInactive() || !validTarget(lease)) return kIOReturnBadArgument;
    auto *node=new PlrScanout;
    if (!node) return kIOReturnNoMemory;
    if (!node->init() || !node->configure(lease) || !node->attach(lease.resource)) {
        node->release();
        return kIOReturnNoResources;
    }
    if (!node->start(lease.resource)) {
        node->detach(lease.resource);
        node->release();
        return kIOReturnNotReady;
    }
    *result=node;
    return kIOReturnSuccess;
}
void quiesceScanout(IOService *provider) {
    auto *node=OSDynamicCast(PlrScanout,provider);
    if(node)node->drainForStop();
}
// The native display holds its port through the attachment. Only the
// exact open port with this scanout's original range may relay frames.
static PlrScanout *scanoutFor(IOService *provider) {
    if (!provider || provider->isInactive()) return nullptr;
    if (!provider->metaCast("PlrFramePort")) return OSDynamicCast(PlrScanout,provider);
    auto *node=OSDynamicCast(PlrScanout,provider->getProvider());
    return node && node->isOpen(provider) &&
        provider->getDeviceMemoryWithIndex(0)==node->getDeviceMemoryWithIndex(0) ? node : nullptr;
}
IOMemoryMap *copyActiveScanout(IOService *provider) {
    auto *node=scanoutFor(provider);
    return node?node->copyTarget():nullptr;
}
IOReturn submitSurfaceFrame(IOService *provider,OSObject *surface,IOMemoryMap *current,
    IOMemoryDescriptor *memory,
    uint64_t allocation,uint64_t stride,uint64_t width,uint64_t height,
    uint32_t format,uint32_t planes) {
    auto *node=scanoutFor(provider);
    if (!node || !memory) return kIOReturnBadArgument;
    const uint64_t length=memory->getLength();
    // Check geometry first so malformed 64-bit dimensions never feed a product.
    const bool valid=width==plrdisplay::geometry.viewW && height==plrdisplay::geometry.viewH &&
        format==bgra && !planes && stride>=width*4 && stride<=65536 && !(stride%4) &&
        allocation>=stride*height && allocation<=length;
#if DEVELOPMENT && defined(ARM64_BOARD_CONFIG_BCM2837)
    // Sample the first accepted shape and bounded rejections. This descriptor
    // is the proposed scanout source, not necessarily the faulting CA surface.
    static unsigned sampled,rejected;
    if (!valid || !__atomic_load_n(&sampled,__ATOMIC_RELAXED)) {
        const unsigned n=valid ? 1 : __atomic_add_fetch(&rejected,1u,__ATOMIC_RELAXED);
        if (valid ? !__atomic_exchange_n(&sampled,1u,__ATOMIC_RELAXED) :
            (n<=8 || !(n & (n-1)))) {
            IOLog("PLR surface bounds ok=%u n=%u w=%llu h=%llu stride=%llu alloc=%llu "
                  "length=%llu format=%x planes=%u\n",
                  unsigned(valid),n,width,height,stride,allocation,length,format,planes);
        }
    }
#endif
    if (!valid) return kIOReturnBadArgument;
    node->retain();
    memory->retain();
    Frame frame{nullptr,memory,allocation,stride,uint32_t(width),uint32_t(height),format,planes};
    const IOReturn result=node->send(frame,surface,current);
    memory->release();
    node->release();
    return result;
}
IOReturn submitCpuFrame(IOService *provider,IOMemoryDescriptor *memory,
    uint64_t allocation,uint64_t stride,uint64_t width,uint64_t height,
    uint32_t format,uint32_t planes) {
    return submitSurfaceFrame(provider,nullptr,nullptr,memory,allocation,stride,width,height,format,planes);
}
IOReturn submitLegacyBlank(IOService *provider,IOMemoryMap *current) {
    auto *node=scanoutFor(provider);
    if (!node || !current) return kIOReturnBadArgument;
    node->retain();
    const IOReturn result=node->sendBlank(current);
    node->release();
    return result;
}
}
