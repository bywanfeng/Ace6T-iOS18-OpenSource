// SPDX-License-Identifier: BSD-2-Clause-Patent
// AppleH13CamIn matching follows NuwaCameraService.cpp (Nuwa, 22G100).
// The PLR110 ADT already carries arm-io/isp. Do not create a second DT node.
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <libkern/OSKextLib.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include "PlrFlash.h"

extern kmod_info_t g_kernel_kmod_info;
extern "C" void plr_camera_init_class(void) __asm__("__GLOBAL__sub_I_PlrCameraService.cpp");
extern "C" void proc_selfname(char *, int);

class AppleH13CamIn : public IOService {
    OSDeclareDefaultStructors(AppleH13CamIn)
    PlrFlash flash;
    IOWorkLoop *loop = nullptr;
    IOTimerEventSource *timer = nullptr;
    bool installed = false;
    bool available = false;
    bool active = false;

    void fault() {
        available = false;
        setProperty("TorchAvailable", false);
        removeProperty("TorchMilliAmp");
        IOLog("PLR torch fault, disabled until reboot\n");
    }

    bool powerDown() {
        if (!active) return true;
        timer->cancelTimeout();
        if (!PlrTorch::off(flash) && !PlrTorch::off(flash)) {
            fault();
            return false;
        }
        active = false;
        setProperty("TorchMilliAmp", uint64_t(0), 32);
        return true;
    }

    static void expired(OSObject *owner, IOTimerEventSource *) {
        auto *self = static_cast<AppleH13CamIn *>(owner);
        self->powerDown();
    }

    static IOReturn apply(OSObject *owner, void *arg, void *, void *, void *) {
        auto *self = static_cast<AppleH13CamIn *>(owner);
        const unsigned ma = *static_cast<unsigned *>(arg);
        if (!self->powerDown()) return kIOReturnIOError;
        if (!ma) return kIOReturnSuccess;
        if (!self->available) return kIOReturnOffline;
        if (self->timer->setTimeoutMS(PlrTorch::kDeadlineMS) != kIOReturnSuccess)
            return kIOReturnNoResources;
        if (!PlrTorch::on(self->flash, ma)) {
            self->timer->cancelTimeout();
            self->fault();
            return kIOReturnIOError;
        }
        self->active = true;
        self->setProperty("TorchMilliAmp", ma, 32);
        return kIOReturnSuccess;
    }

    void closeTorch() {
        if (installed) {
            unsigned ma = 0;
            loop->runAction(apply, this, &ma);
            loop->removeEventSource(timer);
            installed = false;
        }
        OSSafeReleaseNULL(timer);
        OSSafeReleaseNULL(loop);
    }

public:
    bool start(IOService *provider) override {
        if (!IOService::start(provider)) return false;
        unsigned opt = 0;
        const bool requested = PE_parse_boot_argn("plr-torch", &opt, sizeof(opt)) && opt == 1;
        if (flash.probe(requested)) {
            loop = IOWorkLoop::workLoop();
            timer = IOTimerEventSource::timerEventSource(this, &AppleH13CamIn::expired);
            installed = loop && timer && loop->addEventSource(timer) == kIOReturnSuccess;
            available = installed;
        }
        setProperty("NativeSandboxGrantProcess", "cameracaptured,mediaserverd");
        setProperty("TorchAvailable", available);
        setProperty("TorchMilliAmp", uint64_t(0), 32);
        setProperty("PLRSensorStreaming", false);
        registerService();
        IOLog("PLR camera AppleH13CamIn published, streaming=0 torch=%u\n", unsigned(available));
        return true;
    }

    IOReturn setProperties(OSObject *properties) override {
        char name[32] = {};
        proc_selfname(name, sizeof(name));
        if (strcmp(name, "cameracaptured") && strcmp(name, "mediaserverd"))
            return kIOReturnNotPermitted;
        auto *dict = OSDynamicCast(OSDictionary, properties);
        if (!dict || dict->getCount() != 1) return kIOReturnBadArgument;
        auto *number = OSDynamicCast(OSNumber, dict->getObject("TorchMilliAmp"));
        if (!number || number->unsigned64BitValue() > PlrTorch::kMaxMA ||
            number->unsigned32BitValue() % PlrTorch::kStepMA) return kIOReturnBadArgument;
        unsigned ma = number->unsigned32BitValue();
        return installed ? loop->runAction(apply, this, &ma) : kIOReturnOffline;
    }

    void stop(IOService *provider) override {
        closeTorch();
        IOService::stop(provider);
    }

    void free() override {
        closeTorch();
        IOService::free();
    }
};
OSDefineMetaClassAndStructors(AppleH13CamIn, IOService)

extern "C" void plr_camera_probe(void) {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("plr-camera", &enabled, sizeof(enabled)) || enabled != 1) return;
    const OSSymbol *name = OSSymbol::withCString("AppleH13CamIn");
    const bool present = !name || OSMetaClass::getMetaClassWithName(name) != nullptr;
    OSSafeReleaseNULL(name);
    if (present) { IOLog("PLR camera class already present or unavailable\n"); return; }
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) { IOLog("PLR camera class unavailable\n"); return; }
    plr_camera_init_class();
    if (OSMetaClass::postModLoad(handle)) { IOLog("PLR camera class registration failed\n"); return; }
    IOService *platform = IOService::getPlatform();
    auto *cam = OSTypeAlloc(AppleH13CamIn);
    const bool attached = platform && cam && cam->init() && cam->attach(platform);
    if (!attached || !cam->start(platform)) {
        if (attached) { cam->stop(platform); cam->detach(platform); }
        IOLog("PLR camera service startup failed\n");
    }
    OSSafeReleaseNULL(cam);
}
