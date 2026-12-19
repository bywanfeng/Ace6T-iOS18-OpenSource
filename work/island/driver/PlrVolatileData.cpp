// SPDX-License-Identifier: BSD-2-Clause-Patent
// Passive, explicit publication only. No hardware access or matching personality.
#include <IOKit/IOLib.h>
#include <IOKit/storage/IOBlockStorageDevice.h>
#include "PlrVolatileData.hpp"
#include "PlrVolatileCore.hpp"
#if TARGET_OS_OSX || !TARGET_OS_IOS
#error iOS IOBlockStorageDevice required
#endif

extern "C" const struct vr_crypto vr_xnu_crypto;

namespace {
struct DataGate {
    IOLock *p=nullptr;
    void lock() { IOLockLock(p); }
    void unlock() { IOLockUnlock(p); }
};
struct DataSlab {
    static uint8_t *take() { return static_cast<uint8_t *>(IOMallocData(plrdata::group)); }
    static void drop(uint8_t *p) { IOFreeData(p,plrdata::group); }
};
IOReturn translate(plrdata::Status status) {
    using plrdata::Status;
    switch (status) {
    case Status::Ok: return kIOReturnSuccess;
    case Status::Offline: return kIOReturnNotReady;
    case Status::BadArgument: return kIOReturnBadArgument;
    case Status::Identity: return kIOReturnBadMedia;
    case Status::NoSpace: return kIOReturnNoSpace;
    case Status::NoMemory: return kIOReturnNoMemory;
    case Status::ShortCopy: return kIOReturnIOError;
    }
    return kIOReturnError;
}
}

class PlrVolatileData final : public IOBlockStorageDevice {
    OSDeclareDefaultStructors(PlrVolatileData)
    DataGate gate{};
    bool online=false;
    unsigned reportedFailure=0;
    OSObject *owner=nullptr;
    plrdata::Disk<DataSlab> disk{};
    static IOReturn report(bool *p,bool value) {
        if (!p) return kIOReturnBadArgument;
        *p=value;
        return kIOReturnSuccess;
    }
    IOReturn sync() {
        if (!gate.p) return kIOReturnNotReady;
        gate.lock();
        bool ready=online;
        gate.unlock();
        return ready ? kIOReturnSuccess : kIOReturnNotReady;
    }
public:
    IOReturn bind(OSObject *pin,const plr_volatile_input &in) {
        if (!pin || owner) return kIOReturnBadArgument;
        pin->retain();
        owner=pin;
        gate.p=IOLockAlloc();
        if (!gate.p) return kIOReturnNoMemory;
        auto status=disk.open(in,vr_xnu_crypto,plrdata::bootWriteLimit);
        if (status==plrdata::Status::Ok) {
            auto s=disk.snapshot();
            IOLog("PLR Data RAM pinned=%llu KiB cap=%llu KiB\n",s.poolBytes>>10,s.cap>>10);
        }
        return translate(status);
    }
    bool start(IOService *parent) override {
        if (!gate.p || !disk.matches(plrdata::expectedUUID) ||
            !parent || !IOBlockStorageDevice::start(parent)) return false;
        gate.lock(); online=true; gate.unlock();
        return true;
    }
    void stop(IOService *parent) override {
        if (gate.p) { gate.lock(); online=false; gate.unlock(); }
        IOBlockStorageDevice::stop(parent);
    }
    void free() override {
        disk.close();
        if (gate.p) IOLockFree(gate.p);
        OSSafeReleaseNULL(owner);
        IOBlockStorageDevice::free();
    }
    bool matches(const uint8_t uuid[16]) {
        if (!gate.p) return false;
        gate.lock();
        bool result=online && disk.matches(uuid);
        gate.unlock();
        return result;
    }
    bool snapshot(plr_volatile_stats *out) {
        if (!gate.p || !out) return false;
        gate.lock();
        bool result=online;
        if (result) *out=disk.snapshot();
        gate.unlock();
        return result;
    }
    IOReturn doEjectMedia() override { return kIOReturnUnsupported; }
    IOReturn doFormatMedia(UInt64) override { return kIOReturnUnsupported; }
    UInt32 doGetFormatCapacities(UInt64 *,UInt32) const override { return 0; }
    char *getVendorString() override { return const_cast<char *>("PLR"); }
    char *getProductString() override { return const_cast<char *>("Data"); }
    char *getRevisionString() override { return const_cast<char *>("1.0"); }
    char *getAdditionalDeviceInfoString() override { return const_cast<char *>("Volatile RAM"); }
    IOReturn reportBlockSize(UInt64 *out) override {
        if (!out) return kIOReturnBadArgument;
        *out=plrdata::sector;
        return kIOReturnSuccess;
    }
    IOReturn reportMaxValidBlock(UInt64 *out) override {
        if (!out) return kIOReturnBadArgument;
        *out=plrdata::logical/plrdata::sector-1;
        return kIOReturnSuccess;
    }
    IOReturn reportMediaState(bool *present,bool *changed) override {
        if (!gate.p) return kIOReturnNotReady;
        gate.lock(); bool ready=online; gate.unlock();
        if (changed) *changed=false;
        return report(present,ready);
    }
    IOReturn reportEjectability(bool *p) override { return report(p,false); }
    IOReturn reportRemovability(bool *p) override { return report(p,false); }
    IOReturn reportWriteProtection(bool *p) override { return report(p,false); }
    IOReturn getWriteCacheState(bool *p) override { return report(p,false); }
    IOReturn setWriteCacheState(bool) override { return kIOReturnUnsupported; }
    IOReturn doSynchronizeCache() override { return sync(); }
    IOReturn doSynchronize(UInt64,UInt64,IOStorageSynchronizeOptions) override { return sync(); }
    IOReturn doUnmap(IOBlockStorageDeviceExtent *,UInt32,IOStorageUnmapOptions) override {
        return kIOReturnUnsupported;
    }
    IOReturn doAsyncReadWrite(IOMemoryDescriptor *buf,UInt64 block,UInt64 count,
                              IOStorageAttributes *,IOStorageCompletion *completion) override {
        if (!buf || !completion || !completion->action) return kIOReturnBadArgument;
        if (!gate.p) return kIOReturnNotReady;
        auto direction=buf->getDirection();
        auto done=[completion](plrdata::Status status,uint64_t n) {
            completion->action(completion->target,completion->parameter,translate(status),n);
        };
        auto status=disk.submit(gate,online,*buf,direction==kIODirectionIn,
                               direction==kIODirectionOut,block,count,buf->getLength(),done);
        if ((status==plrdata::Status::NoSpace || status==plrdata::Status::NoMemory) &&
            !__atomic_exchange_n(&reportedFailure,1u,__ATOMIC_RELAXED)) {
            plr_volatile_stats s{};
            if (snapshot(&s))
                IOLog("PLR Data refusal rc=%x used=%llu cap=%llu sectors=%llu\n",
                      unsigned(translate(status)),s.usedBytes,s.cap,count);
        }
        return translate(status);
    }
};
OSDefineMetaClassAndStructors(PlrVolatileData, IOBlockStorageDevice)

bool plr_volatile_data_matches(IOService *provider,const uint8_t uuid[16]) {
    if (!provider || !uuid) return false;
    auto *d=OSDynamicCast(PlrVolatileData,provider);
    return d && d->matches(uuid);
}
bool plr_volatile_data_stats(IOService *provider,plr_volatile_stats *stats) {
    if (!provider || !stats) return false;
    auto *d=OSDynamicCast(PlrVolatileData,provider);
    return d && d->snapshot(stats);
}

IOReturn plr_publish_volatile_data(IOService *parent,OSObject *pin,const plr_volatile_input *input) {
    static unsigned claimed;
    if (!parent || !pin || !input) return kIOReturnBadArgument;
    if (__atomic_exchange_n(&claimed,1,__ATOMIC_ACQ_REL)) return kIOReturnBusy;
    auto *d=new PlrVolatileData;
    IOReturn status=kIOReturnNoMemory;
    if (d && d->init(nullptr)) {
        status=d->bind(pin,*input);
        if (status==kIOReturnSuccess) {
            status=kIOReturnNotReady;
            if (d->attach(parent)) {
                if (d->start(parent)) {
                    d->registerService();
                    status=kIOReturnSuccess;
                } else d->detach(parent);
            }
        }
    }
    OSSafeReleaseNULL(d);
    if (status!=kIOReturnSuccess) __atomic_store_n(&claimed,0,__ATOMIC_RELEASE);
    return status;
}
