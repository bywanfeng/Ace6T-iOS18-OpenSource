// SPDX-License-Identifier: BSD-2-Clause-Patent
// IOHID clients are published only after calibrated sensor samples arrive.
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOCatalogue.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <kern/thread.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSIterator.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSUnserialize.h>
#include <mach/kmod.h>
#include "PlrMotion.hpp"

extern kmod_info_t g_kernel_kmod_info;
extern "C" void plr_motion_init_class(void) __asm__("__GLOBAL__sub_I_PlrMotionHid.cpp");

using namespace plrmotion;
class PlrMotionHid final : public IOHIDDevice {
    OSDeclareDefaultStructors(PlrMotionHid)
    unsigned sensor = Count;
    IOWorkLoop *loop = nullptr;
    IOBufferMemoryDescriptor *report = nullptr;
public:
    IOWorkLoop *getWorkLoop() const override {return loop;}
    OSString *newTransportString() const override {return OSString::withCString("Built-In");}
    OSString *newProductString() const override {
        const char *products[] = {"PLR110 Accelerometer", "PLR110 Gyroscope", "PLR110 Magnetometer"};
        return sensor < Count ? OSString::withCString(products[sensor]) : nullptr;
    }
    OSNumber *newLocationIDNumber() const override {return OSNumber::withNumber(sensor + 1, 32);}
    IOReturn newReportDescriptor(IOMemoryDescriptor **out) const override {
        if (!out || sensor >= Count) return kIOReturnBadArgument;
        const auto descriptor = hidDescriptor(sensor);
        *out = IOBufferMemoryDescriptor::withBytes(descriptor.bytes, sizeof(descriptor.bytes), kIODirectionNone);
        return *out ? kIOReturnSuccess : kIOReturnNoMemory;
    }
    bool start(IOService *provider) override {
        loop = IOWorkLoop::workLoop();
        report = IOBufferMemoryDescriptor::withCapacity(6, kIODirectionNone);
        return loop && report && setProperty("Built-In", true) && setProperty("HIDDefaultBehavior", true)
               && setProperty("ReportInterval", sensor == Mag ? 40000 : 20000, 32)
               && IOHIDDevice::start(provider);
    }
    void stop(IOService *provider) override {
        IOHIDDevice::stop(provider);
    }
    void free() override {
        OSSafeReleaseNULL(report);
        OSSafeReleaseNULL(loop);
        IOHIDDevice::free();
    }
    static PlrMotionHid *publish(unsigned index) {
        auto *provider = IOService::getPlatform();
        auto *dev = new PlrMotionHid;
        if (!dev) return nullptr;
        dev->sensor = index;
        if (provider && dev->init() && dev->attach(provider)) {
            if (dev->start(provider)) return dev;
            dev->detach(provider);
        }
        dev->release();
        return nullptr;
    }
    IOReturn submit(const Sample &sample) {
        if (isInactive() || !report) return kIOReturnOffline;
        static_assert(sizeof(sample.xyz) == 6);
        memcpy(report->getBytesNoCopy(), sample.xyz, sizeof(sample.xyz));
        return handleReport(report, kIOHIDReportTypeInput, 0);
    }
};
OSDefineMetaClassAndStructors(PlrMotionHid, IOHIDDevice)

namespace {
bool install() {
    if (OSKextLoadKextWithIdentifier("com.apple.iokit.IOHIDFamily") != kOSReturnSuccess) return false;
    auto *name = OSSymbol::withCString("IOHIDDevice");
    auto *meta = name ? OSMetaClass::getMetaClassWithName(name) : nullptr;
    OSSafeReleaseNULL(name);
    if (!meta || meta->getClassSize() != 208) return false;
    auto *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) return false;
    plr_motion_init_class();
    if (OSMetaClass::postModLoad(handle) != kOSReturnSuccess) return false;
    // IOParentMatch scopes the non-deferred personality to these devices only.
    static const char personality[] =
        "<array><dict>"
        "<key>CFBundleIdentifier</key><string>com.apple.iokit.IOHIDFamily</string>"
        "<key>IOClass</key><string>IOHIDEventDriver</string>"
        "<key>IOProviderClass</key><string>IOHIDInterface</string>"
        "<key>IOParentMatch</key><dict>"
        "<key>IOProviderClass</key><string>PlrMotionHid</string></dict>"
        "<key>Transport</key><string>Built-In</string>"
        "<key>HIDDefaultBehavior</key><string></string>"
        "<key>IOProbeScore</key><integer>1000</integer></dict></array>";
    auto *obj = OSUnserializeXML(personality);
    auto *drivers = OSDynamicCast(OSArray, obj);
    const bool added = drivers && gIOCatalogue && gIOCatalogue->addDrivers(drivers, false);
    OSSafeReleaseNULL(obj);
    return added;
}
bool hasDriver(IORegistryEntry *from, unsigned depth) {
    if (!depth) return false;
    auto *it = from->getChildIterator(gIOServicePlane);
    if (!it) return false;
    bool found = false;
    while (auto *obj = it->getNextObject()) {
        auto *child = OSDynamicCast(IORegistryEntry, obj);
        if (!child) continue;
        found = child->metaCast("IOHIDEventDriver") || hasDriver(child, depth - 1);
        if (found) break;
    }
    it->release();
    return found;
}

// SPSC queue with bounded backlog. The GLINK owner never waits for IOKit.
constexpr unsigned slots = 32;
struct Entry {unsigned sensor; Sample sample;};
Entry queue[slots];
unsigned head, tail, stopping, drops;
bool launched;
void worker(void *, wait_result_t) {
    if (!install()) {
        IOLog("PLR motion HID registration failed\n");
        __atomic_store_n(&stopping, 1u, __ATOMIC_RELEASE);
        return;
    }
    PlrMotionHid *devices[Count]{};
    unsigned delivered[Count]{};
    bool driver[Count]{}, tried[Count]{};
    while (!__atomic_load_n(&stopping, __ATOMIC_ACQUIRE)) {
        const unsigned pos = __atomic_load_n(&head, __ATOMIC_RELAXED);
        if (pos == __atomic_load_n(&tail, __ATOMIC_ACQUIRE)) {IOSleep(8); continue;}
        const Entry entry = queue[pos];
        __atomic_store_n(&head, (pos + 1) % slots, __ATOMIC_RELEASE);
        const unsigned i = entry.sensor;
        auto *&dev = devices[i];
        if (!tried[i]) {
            tried[i] = true;
            dev = PlrMotionHid::publish(i);
            IOLog("PLR motion %s HID published=%u\n", names[i], unsigned(dev != nullptr));
        }
        if (!dev) continue;
        const auto rc = dev->submit(entry.sample);
        if (!delivered[i] || (!(delivered[i] % 50) && !driver[i]) || !(delivered[i] % 1500)) {
            driver[i] = hasDriver(dev, 3);
            IOLog("PLR motion %s HID driver=%u rc=%#x attempts=%u drops=%u\n", names[i],
                  unsigned(driver[i]), unsigned(rc), delivered[i] + 1, __atomic_load_n(&drops, __ATOMIC_RELAXED));
        }
        ++delivered[i];
    }
    for (auto *dev : devices) {
        if (!dev) continue;
        dev->terminate();
        dev->release();
    }
}
}
void plr_motion_submit(unsigned sensor, const Sample &sample) {
    if (sensor >= Count || !sample.ticks || !sample.accuracy || __atomic_load_n(&stopping, __ATOMIC_ACQUIRE)) return;
    const unsigned pos = __atomic_load_n(&tail, __ATOMIC_RELAXED);
    const unsigned next = (pos + 1) % slots;
    if (next == __atomic_load_n(&head, __ATOMIC_ACQUIRE)) {
        __atomic_fetch_add(&drops, 1u, __ATOMIC_RELAXED);
        return;
    }
    queue[pos] = {sensor, sample};
    __atomic_store_n(&tail, next, __ATOMIC_RELEASE);
    if (!launched) {
        launched = true;
        thread_t thread;
        const auto status = kernel_thread_start(worker, nullptr, &thread);
        if (status == KERN_SUCCESS) thread_deallocate(thread);
        else {
            IOLog("PLR motion HID worker failed=%d\n", status);
            __atomic_store_n(&stopping, 1u, __ATOMIC_RELEASE);
        }
    }
}
void plr_motion_stop_hid() {__atomic_store_n(&stopping, 1u, __ATOMIC_RELEASE);}
