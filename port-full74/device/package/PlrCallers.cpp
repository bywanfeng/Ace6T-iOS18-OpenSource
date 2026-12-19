// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrCallers.hpp"
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOSubMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <libkern/c++/OSData.h>

extern "C" void plr_display_tree(unsigned);

namespace plrpanel {
IOReturn offerTouch(IOService *client, IOService *nub) {
    if (!client || !nub || client->isInactive() || nub->isInactive() ||
        client->getProvider() != nub || strcmp(nub->getName(), "plr-touch"))
        return kIOReturnBadArgument;
    IOService *resources = IOService::getResourceService();
    OSObject *obj = resources ? resources->copyProperty(touchOwner) : nullptr;
    IOService *service = OSDynamicCast(IOService, obj);
    IOReturn result = kIOReturnNotReady;
    if (service && service != client && service != nub && !service->isInactive()) {
        PlrTouchBus bus{};
        result = service->callPlatformFunction(touchQuery, false, nub, client, &bus, nullptr);
        if (result == kIOReturnSuccess) {
            if (bus.nub != nub || bus.owner != service || !bus.acquire ||
                !bus.release || !bus.asserted || service->isInactive() ||
                client->isInactive() || client->getProvider() != nub) {
                result = kIOReturnBadArgument;
            } else {
                // plr_supply_touch copies the callbacks and retains both objects.
                result = plr_supply_touch(bus);
            }
        }
    }
    OSSafeReleaseNULL(obj);
    return result;
}

IOReturn present(IOService *client, IOService *owner, const Frame &f) {
    if (!client || !owner || client->isInactive() || owner->isInactive() ||
        client->getProvider() != owner || !owner->isOpen(client))
        return kIOReturnNotOpen;
    if (!f.scan || !f.canvas || f.width != plrdisplay::geometry.viewW ||
        f.height != plrdisplay::geometry.viewH || f.format != bgra || f.planes ||
        f.stride < f.width * 4ull || f.stride > 65536 || (f.stride & 3))
        return kIOReturnBadArgument;
    const uint64_t size = f.stride * f.height;
    if (size > f.allocation || f.allocation > f.canvas->getLength() ||
        !f.scan->getVirtualAddress() || !f.scan->getPhysicalAddress() ||
        (f.scan->getMapOptions() & kIOMapReadOnly) ||
        !f.scan->getMemoryDescriptor() || f.scan->getMemoryDescriptor() == f.canvas ||
        f.scan->getMemoryDescriptor() != owner->getDeviceMemoryWithIndex(0))
        return kIOReturnBadArgument;
    // The callee also compares the map to the current console and boot_args.
    // Independently require one physically contiguous mapped target.
    IOByteCount contiguous = 0;
    if (f.scan->getPhysicalSegment(0, &contiguous, kIOMemoryMapperNone) != f.scan->getPhysicalAddress() ||
        !f.scan->getLength() || contiguous < f.scan->getLength())
        return kIOReturnBadArgument;
    if (owner->callPlatformFunction(scanGrant, false, client, f.scan, nullptr, nullptr)
        != kIOReturnSuccess)
        return kIOReturnNotPermitted;
    // IOSurface allocations may have page padding after the last visible
    // row. Trim only the trailing slack. Preserve every in-row padding byte.
    f.scan->retain();
    IOMemoryDescriptor *input = f.canvas;
    if (input->getLength() == size) {
        input->retain();
    } else {
        input = IOSubMemoryDescriptor::withSubRange(input, 0, size,
            IOOptionBits(kIODirectionOut) | IOOptionBits(kIOMemoryThreadSafe));
    }
    IOReturn result = kIOReturnNoMemory;
    if (input) {
        result = input->prepare(kIODirectionOut);
        if (result == kIOReturnSuccess) {
            if (!client->isInactive() && !owner->isInactive() && owner->isOpen(client))
                result = plr_present_frame(f.scan, input, size_t(f.stride), f.canvas);
            else
                result = kIOReturnNotOpen;
            const IOReturn completed = input->complete(kIODirectionOut);
            if (result == kIOReturnSuccess) result = completed;
        }
        input->release();
    }
    f.scan->release();
    return result;
}
} // namespace plrpanel

// The opened CPU port is the display provider. Its sole IOService child
// is the native framebuffer. Keep the interlocked scanout one level above
// it, outside the list of display children enumerated by userspace.
class PlrFramePort final : public IOService {
    OSDeclareDefaultStructors(PlrFramePort)
    IOLock *gate = nullptr;
    IOService *source = nullptr;
    IORegistryEntry *tree = nullptr;
    bool attachDisplay(IOService *provider) {
        // Nuwa LegacyDisplayProbe phase 4, with D74AP logical screen data.
        // Do not import Apple register, timing or power properties.
        auto *ranges=provider->getDeviceMemory();
        if (!ranges || !provider->getDeviceMemoryWithIndex(0)) return false;
        setDeviceMemory(ranges);
        const char type[]="display-subsystem";
        const uint32_t pitch=460;
        auto *kind=OSData::withBytes(type,sizeof(type));
        auto *dots=OSData::withBytes(&pitch,sizeof(pitch));
        const bool valid=kind && dots && setProperty("device_type",kind) &&
                         setProperty("dot-pitch",dots);
        OSSafeReleaseNULL(kind);
        OSSafeReleaseNULL(dots);
        if (!valid) return false;
        auto *parent=IORegistryEntry::fromPath("/arm-io",gIODTPlane);
        if (!parent) return false;
        setName("disp0",gIODTPlane);
        if (!attachToParent(parent,gIODTPlane)) {
            parent->release();
            return false;
        }
        tree=parent;
        plr_display_tree(1);
        return true;
    }
public:
    bool start(IOService *provider) override {
        if (!provider || strcmp(provider->getName(), "plr-scanout") ||
            !IOService::start(provider)) return false;
        gate = IOLockAlloc();
        if (!gate || !provider->open(this)) {
            IOService::stop(provider);
            return false;
        }
        if (!attachDisplay(provider)) {
            plr_display_tree(2);
            provider->close(this);
            IOService::stop(provider);
            return false;
        }
        source = provider;
        registerService();
        return true;
    }
    IOReturn message(UInt32 type, IOService *provider, void *arg) override {
        if (type != plrpanel::frameReady) return IOService::message(type, provider, arg);
        if (!gate || !provider || !arg) return kIOReturnBadArgument;
        IOLockLock(gate);
        IOReturn r = kIOReturnNotOpen;
        if (source == provider && !isInactive())
            r = plrpanel::present(this, provider, *static_cast<const plrpanel::Frame *>(arg));
        IOLockUnlock(gate);
        return r;
    }
    void stop(IOService *provider) override {
        IOLockLock(gate);
        IOService *closing = source;
        source = nullptr;
        IOLockUnlock(gate);
        if (tree) {
            detachFromParent(tree,gIODTPlane);
            OSSafeReleaseNULL(tree);
            plr_display_tree(3);
        }
        if (closing) closing->close(this);
        IOService::stop(provider);
    }
    void free() override {
        if (gate) IOLockFree(gate);
        IOService::free();
    }
};
OSDefineMetaClassAndStructors(PlrFramePort, IOService)
