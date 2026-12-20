// SPDX-License-Identifier: BSD-2-Clause-Patent
// Passive, explicit publication only. No hardware access or matching personality.
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/storage/IOBlockStorageDevice.h>
#include <IOKit/storage/IOStorage.h>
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
    bool try_lock() { return IOLockTryLock(p); }
    void unlock() { IOLockUnlock(p); }
};
static uint64_t plrDataUs() {
    uint64_t ns=0;
    absolutetime_to_nanoseconds(mach_absolute_time(),&ns);
    return ns/1000;
}
struct TimedGate {
    DataGate &gate;
    uint64_t start=plrDataUs(), entered=0, left=0, waited=0;
    void lock() {
        auto attempt=entered ? plrDataUs() : start;
        gate.lock();
        entered=plrDataUs();
        if (entered>=attempt) waited+=entered-attempt;
    }
    void unlock() { left=plrDataUs(); gate.unlock(); }
    void observe(unsigned op,uint64_t blocks,plrdata::Status status) const {
        if (!entered || entered<start || left<entered || waited>left-start) return;
        static uint64_t throttle[3][2];
        const bool slow=left-start>=4000 || waited>=2000;
        const bool failed=status!=plrdata::Status::Ok;
        if (!failed && !slow) return;
        uint64_t *stamp=&throttle[op][failed];
        uint64_t old=__atomic_load_n(stamp,__ATOMIC_RELAXED);
        if (old && (old>=left || left-old<250000)) return;
        if (__atomic_compare_exchange_n(stamp,&old,left,false,__ATOMIC_RELAXED,__ATOMIC_RELAXED))
            IOLog("PLR ramio v1 us=%llu op=%u blocks=%llu gate_us=%llu work_us=%llu rc=%u\n",
                  start,op,blocks,waited,left-start-waited,unsigned(status));
    }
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
    unsigned counts[7]={};
    OSObject *owner=nullptr;
    plrdata::Disk<DataSlab> disk{};
    // Record counters only. A lost first failure must not leave later
    // checks with no indication of a full pool, allocation or I/O error.
    void sample(unsigned cause) {
        unsigned *counter=&counts[cause];
        unsigned n=__atomic_add_fetch(counter,1u,__ATOMIC_RELAXED);
        unsigned period=cause>=3 ? 256 : (cause==2 ? 1024 : 4096);
        if ((n&(n-1)) && n%period) return;
        gate.lock();
        auto s=disk.snapshot();
        auto r=disk.recycling();
        auto us=plrDataUs();
        plrdata::Refusal records[3]={disk.refusal(0),disk.refusal(1),disk.refusal(2)};
        gate.unlock();
        for (const auto &f:records) {
            if (f.cause && (n==1 || cause<3 || !(n%1024u))) printFirst(f);
        }
        IOLog("PLR ramdisk v1 cause=%u usedKiB=%llu capKiB=%llu poolKiB=%llu freePages=%llu "
              "trim=%llu reclaimed=%llu zero=%llu full=%llu alloc=%llu short=%llu\n",
              cause,s.usedBytes>>10,s.cap>>10,s.poolBytes>>10,r.freePages,
              r.unmaps,r.pagesTrimmed,r.zeroPages,s.spaceRefusals,s.allocRefusals,s.shortCopies);
        IOLog("PLR ramslab v1 us=%llu poolKiB=%llu pinnedKiB=%llu idleKiB=%llu "
              "pendingKiB=%llu returnedKiB=%llu splitTrim=%llu splitZero=%llu\n",
              us,s.poolBytes>>10,r.pinnedBytes>>10,r.idleBytes>>10,r.pendingBytes>>10,
              r.returnedBytes>>10,r.splitTrim,r.splitZero);
    }
    static void printFirst(const plrdata::Refusal &f) {
        IOLog("PLR ramfirst v1 us=%llu n=%llu cause=%u write=%u block=%llu blocks=%llu usedKiB=%llu poolKiB=%llu freePages=%llu\n",
              f.us,f.serial,f.cause,f.write,f.block,f.blocks,f.usedKiB,f.poolKiB,f.freePages);
    }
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
        auto status=disk.open(in,vr_xnu_crypto,plrdata::bootWriteLimit,true);
        if (status==plrdata::Status::Ok) {
            auto *features=OSDictionary::withCapacity(1);
            if (!features) return kIOReturnNoMemory;
            bool configured=features->setObject(kIOStorageFeatureUnmap,kOSBooleanTrue) &&
                            setProperty(kIOStorageFeaturesKey,features) &&
                            setProperty(kIOMaximumByteCountWriteKey,plrdata::maxWrite,64);
            features->release();
            if (!configured) return kIOReturnNoMemory;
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
        plrdata::Refusal records[3]={disk.refusal(0),disk.refusal(1),disk.refusal(2)};
        gate.unlock();
        if (result) for (const auto &f:records) if (f.cause) printFirst(f);
        return result;
    }
    bool tryStats(plr_volatile_stats &s) {
        if (!gate.p || !IOLockTryLock(gate.p)) return false;
        bool result=online;
        if (result) s=disk.snapshot();
        gate.unlock();
        return result;
    }
    void packIdle() {
        // One low-priority pass per minute, independent of the request path.
        // Stop at contention, one traversal, 16 MiB moved, or a 6 ms budget.
        // A running slice (including its frees) can finish after the budget.
        const uint64_t start=plrDataUs();
        plrdata::PackStats report{};
        for (unsigned step=0;step<1024;++step) {
            if (!disk.packStep(gate,online,report) || plrDataUs()-start>=6000) break;
        }
        if (report.scanned || report.dropped || report.busy)
            IOLog("PLR rampack v1 us=%llu took_us=%llu scan=%u moved=%u dropped=%u busy=%u\n",
                  start,plrDataUs()-start,report.scanned,report.moved,report.dropped,report.busy);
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
    IOReturn doUnmap(IOBlockStorageDeviceExtent *list,UInt32 count,IOStorageUnmapOptions options) override {
        if (!gate.p) return kIOReturnNotReady;
        if ((options & kIOStorageUnmapOptionReserved) ||
            ((options & kIOStorageUnmapOptionWhole) && count!=1)) return kIOReturnBadArgument;
        TimedGate measured{gate};
        auto status=disk.discard(measured,online,list,count);
        measured.observe(2,0,status);
        sample(status==plrdata::Status::Ok ? 2u : 6u);
        return translate(status);
    }
    IOReturn doAsyncReadWrite(IOMemoryDescriptor *buf,UInt64 block,UInt64 count,
                              IOStorageAttributes *,IOStorageCompletion *completion) override {
        if (!buf || !completion || !completion->action) return kIOReturnBadArgument;
        if (!gate.p) return kIOReturnNotReady;
        auto direction=buf->getDirection();
        TimedGate measured{gate};
        auto done=[this,completion,direction,&measured,count](plrdata::Status status,uint64_t n) {
            measured.observe(direction==kIODirectionOut?1u:0u,count,status);
            if (status!=plrdata::Status::Ok) sample(5);
            else if (direction==kIODirectionOut) sample(1);
            completion->action(completion->target,completion->parameter,translate(status),n);
        };
        auto status=disk.submit(measured,online,*buf,direction==kIODirectionIn,
                               direction==kIODirectionOut,block,count,buf->getLength(),done,measured.start);
        if (status!=plrdata::Status::Ok) measured.observe(direction==kIODirectionOut?1u:0u,count,status);
        if (status==plrdata::Status::NoSpace) sample(3);
        else if (status==plrdata::Status::NoMemory) sample(4);
        else if (status!=plrdata::Status::Ok) sample(6);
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
