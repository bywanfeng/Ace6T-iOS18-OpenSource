// SPDX-License-Identifier: BSD-2-Clause-Patent
// Passive source component. No matching personality or automatic invocation.
#include <IOKit/IOLib.h>
#include <IOKit/storage/IOBlockStorageDevice.h>
#include "PlrReadOnly.hpp"
#include "PlrRequest.hpp"
#if TARGET_OS_OSX || !TARGET_OS_IOS
#error Select the iOS IOBlockStorageDevice interface
#endif
extern "C" const struct vr_crypto vr_xnu_crypto;
struct PlrGate {
    IOLock *p = nullptr;
    void lock() { IOLockLock(p); }
    void unlock() { IOLockUnlock(p); }
};
class PlrReadOnly final : public IOBlockStorageDevice {
    OSDeclareDefaultStructors(PlrReadOnly)
    PlrGate gate = {};
    bool online = false;
    void *workspace = nullptr;
    size_t bytes = 0;
    OSObject *owner = nullptr;
    plr_disk disk = {};
    static IOReturn report(bool *p, bool value) {
        if (!p) return kIOReturnBadArgument;
        *p = value;
        return kIOReturnSuccess;
    }
    static size_t copyOut(void *object, uint64_t offset, const uint8_t *data, size_t n) {
        return static_cast<IOMemoryDescriptor *>(object)->writeBytes(offset, data, n);
    }
public:
    bool bind(OSObject *pin, const plr_plan *plan, const plr_input *in) {
        if (!pin || owner || !in || !(bytes = plr_workspace(plan))) return false;
        pin->retain();
        owner = pin;
        gate.p = IOLockAlloc();
        workspace = IOMallocAligned(bytes, 16);
        return gate.p && workspace &&
            plr_open(&disk, plan, in, workspace, bytes, &vr_xnu_crypto) == PLR_OK;
    }
    bool start(IOService *parent) override {
        if (!disk.plan || !gate.p || !parent || !IOBlockStorageDevice::start(parent)) return false;
        gate.lock();
        online = true;
        gate.unlock();
        return true;
    }
    void stop(IOService *parent) override {
        if (gate.p) { gate.lock(); online = false; gate.unlock(); }
        IOBlockStorageDevice::stop(parent);
    }
    void free() override {
        if (workspace) IOFreeAligned(workspace, bytes);
        if (gate.p) IOLockFree(gate.p);
        OSSafeReleaseNULL(owner);
        IOBlockStorageDevice::free();
    }
    bool matchesUUID(const uint8_t uuid[16]) {
        if (!gate.p) return false;
        gate.lock();
        bool ok = online && plr::sameUUID(disk, uuid);
        gate.unlock();
        return ok;
    }
    IOReturn doEjectMedia() override { return kIOReturnUnsupported; }
    IOReturn doFormatMedia(UInt64) override { return kIOReturnNotWritable; }
    UInt32 doGetFormatCapacities(UInt64 *, UInt32) const override { return 0; }
    char *getVendorString() override { return const_cast<char *>("PLR"); }
    char *getProductString() override {
        return const_cast<char *>(disk.plan == &plr_OS ? "OS" : "SystemOS");
    }
    char *getRevisionString() override { return const_cast<char *>("1.0"); }
    char *getAdditionalDeviceInfoString() override { return const_cast<char *>("Read-only RAM"); }
    IOReturn reportBlockSize(UInt64 *value) override {
        if (!value) return kIOReturnBadArgument;
        *value = PLR_SECTOR;
        return kIOReturnSuccess;
    }
    IOReturn reportMaxValidBlock(UInt64 *value) override {
        if (!value) return kIOReturnBadArgument;
        if (!disk.plan) return kIOReturnNotReady;
        *value = disk.plan->bytes / PLR_SECTOR - 1;
        return kIOReturnSuccess;
    }
    IOReturn reportMediaState(bool *present, bool *changed) override {
        if (!gate.p) return kIOReturnNotReady;
        gate.lock();
        const bool ready = online;
        gate.unlock();
        if (changed) *changed = false;
        return report(present, ready);
    }
    IOReturn reportEjectability(bool *v) override { return report(v, false); }
    IOReturn reportRemovability(bool *v) override { return report(v, false); }
    IOReturn reportWriteProtection(bool *v) override { return report(v, true); }
    IOReturn getWriteCacheState(bool *v) override { return report(v, false); }
    IOReturn setWriteCacheState(bool) override { return kIOReturnUnsupported; }
    IOReturn doSynchronizeCache() override { return kIOReturnSuccess; }
    IOReturn doSynchronize(UInt64, UInt64, IOStorageSynchronizeOptions) override { return kIOReturnSuccess; }
    IOReturn doUnmap(IOBlockStorageDeviceExtent *, UInt32, IOStorageUnmapOptions) override {
        return kIOReturnNotWritable;
    }
    IOReturn doAsyncReadWrite(IOMemoryDescriptor *buf, UInt64 block, UInt64 count,
                              IOStorageAttributes *, IOStorageCompletion *completion) override {
        if (!buf || !completion || !completion->action) return kIOReturnBadArgument;
        if (!gate.p) return kIOReturnNotReady;
        const auto direction = buf->getDirection();
        auto done = [completion](bool ok, uint64_t n) {
            completion->action(completion->target, completion->parameter,
                               ok ? kIOReturnSuccess : kIOReturnIOError, n);
        };
        switch (plr::submit(gate, online, disk, direction == kIODirectionIn,
                            (direction & kIODirectionOut) != 0, block, count, buf->getLength(),
                            copyOut, buf, done)) {
            case plr::Request::Accepted: return kIOReturnSuccess;
            case plr::Request::Offline: return kIOReturnNotReady;
            case plr::Request::ReadOnly: return kIOReturnNotWritable;
            case plr::Request::BadArgument: return kIOReturnBadArgument;
        }
        return kIOReturnIOError;
    }
};
OSDefineMetaClassAndStructors(PlrReadOnly, IOBlockStorageDevice)

bool plr_provider_matches(IOService *provider, const uint8_t uuid[16]) {
    if (!provider || !uuid) return false;
    auto *p = OSDynamicCast(PlrReadOnly, provider);
    return p && p->matchesUUID(uuid);
}

IOReturn plr_publish_pair(IOService *parent, OSObject *owner,
                          const plr_input *os, const plr_input *system) {
    // At most one pair per boot. A failed prepare or attach publishes neither.
    static unsigned claimed;
    if (!parent || !owner || !os || !system) return kIOReturnBadArgument;
    if (__atomic_exchange_n(&claimed, 1, __ATOMIC_ACQ_REL)) return kIOReturnBusy;
    const plr_plan *plans[] = { &plr_OS, &plr_SystemOS };
    const plr_input *inputs[] = { os, system };
    PlrReadOnly *dev[2] = {};
    bool attached[2] = {}, started[2] = {};
    IOReturn status = kIOReturnNoMemory;
    for (unsigned i = 0; i < 2; i++) {
        dev[i] = new PlrReadOnly;
        if (!dev[i] || !dev[i]->init(nullptr)) goto out;
        if (!dev[i]->bind(owner, plans[i], inputs[i])) { status = kIOReturnError; goto out; }
    }
    status = kIOReturnNotReady;
    for (unsigned i = 0; i < 2; i++) {
        attached[i] = dev[i]->attach(parent);
        if (!attached[i]) goto out;
        started[i] = dev[i]->start(parent);
        if (!started[i]) goto out;
    }
    for (auto *d : dev) d->registerService();
    status = kIOReturnSuccess;
out:
    for (int i = 1; i >= 0; i--) {
        if (status != kIOReturnSuccess) {
            if (started[i]) dev[i]->stop(parent);
            if (attached[i]) dev[i]->detach(parent);
        }
        OSSafeReleaseNULL(dev[i]);
    }
    if (status != kIOReturnSuccess) __atomic_store_n(&claimed, 0, __ATOMIC_RELEASE);
    return status;
}
