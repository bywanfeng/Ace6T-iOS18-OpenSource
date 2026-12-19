// SPDX-License-Identifier: BSD-2-Clause-Patent
// Topaz 0138 / Raphael 0122: QuartzCore waits for an accelerator class even
// on CPU display paths. Keep Apple's superclass and UniXNU's offline child.
// Do not advertise a Metal plugin, GPU methods, command queues or fences.
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <libkern/c++/OSIterator.h>
#include <libkern/c++/OSSymbol.h>
#include <libkern/OSKextLib.h>
#include <pexpert/pexpert.h>
#include <mach/kmod.h>

extern kmod_info_t g_kernel_kmod_info;
extern "C" void plr_accel_init(void) __asm__("__GLOBAL__sub_I_NativeOfflineAccelerator.cpp");
extern "C" IOService *native_offline_accelerator_allocate(void);
extern "C" void plr_cpu_display_publish(void);
extern "C" void plr_cpu_display_publish_offline(void);
extern "C" void plr_gpu_start(void);

namespace {
constexpr const char *baseName = "IOAcceleratorES";

// Use the same class lookup as the renderer, outside preModLoad/postModLoad.
int matches(IOService *expected) {
    auto *dict = IOService::serviceMatching(baseName);
    if (!dict) return -1;
    auto *iter = IOService::getMatchingServices(dict);
    dict->release();
    // XNU returns NULL for an empty result set.
    if (!iter) return expected ? -1 : 0;
    int count = 0;
    bool found = false;
    while (auto *obj = iter->getNextObject()) {
        found |= (obj == expected);
        ++count;
    }
    iter->release();
    return !expected || found ? count : -1;
}

IOReturn publish() {
    const auto rc = OSKextLoadKextWithIdentifier("com.apple.iokit.IOGPUFamily");
    if (rc != kOSReturnSuccess) return rc;
    const auto *key = OSSymbol::withCString(baseName);
    const auto *parent = key ? OSMetaClass::getMetaClassWithName(key) : nullptr;
    OSSafeReleaseNULL(key);
    if (!parent || parent->getClassSize()!=sizeof(IOService)) return kIOReturnNotFound;
    const int existing = matches(nullptr);
    if (existing != 0) {
        IOLog("PLR IOAcceleratorES existing=%d, keeping current providers\n", existing);
        return existing == 1 ? kIOReturnSuccess : kIOReturnNotReady;
    }
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) return kIOReturnNoResources;
    plr_accel_init();
    const auto status = OSMetaClass::postModLoad(handle);
    if (status) return status;

    auto *host = IOService::getResourceService();
    auto *service = native_offline_accelerator_allocate();
    if (!host || !service || service->getMetaClass()->getSuperClass() != parent ||
        !service->init() || !service->attach(host)) {
        OSSafeReleaseNULL(service);
        return kIOReturnNotAttached;
    }
    service->registerService(kIOServiceSynchronous);
    const int count = matches(service);
    IOLog("PLR IOAcceleratorES matches=%d provider=NativeOfflineAccelerator cpu=1\n", count);
    service->release();
    return count==1 ? kIOReturnSuccess : kIOReturnNotReady;
}
}

extern "C" void plr_cpu_display_publish_offline(void) {
    const auto status = publish();
    if (status) IOLog("PLR IOAcceleratorES unavailable rc=%x\n", unsigned(status));
}

extern "C" void plr_cpu_display_publish(void) {
    unsigned uc = 0;
    PE_parse_boot_argn("plr-a829-uc", &uc, sizeof(uc));
    if (uc == 1) {
        // Defer IOAcceleratorES publication to AGXAccelerator in PlrA829UserClient
        // so there is strictly one IOAcceleratorES provider. PlrA829 falls back
        // to plr_cpu_display_publish_offline() if GPU bring-up fails.
        plr_gpu_start();
        return;
    }
    const auto status = publish();
    // GPU scale is a kernel-only presentation backend. It never adds a
    // second accelerator, and boot does not wait for GPU setup.
    if(!status) plr_gpu_start();
    if (status) IOLog("PLR IOAcceleratorES unavailable rc=%x\n", unsigned(status));
}
