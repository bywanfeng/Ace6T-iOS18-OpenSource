// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrLegacyStart.hpp"
#include <IOKit/IOLib.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSSymbol.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
extern kmod_info_t g_kernel_kmod_info;
extern "C" void plr_legacy_init() __asm__("__GLOBAL__sub_I_NativeLegacyDisplay.cpp");
extern "C" IOService *native_legacy_display_allocate(void);
namespace {
unsigned state;
bool setting(const char *name,unsigned expected) {
    unsigned n=0;
    return PE_parse_boot_argn(name,&n,sizeof(n)) && n==expected;
}
bool initializeFamily() {
    if(__atomic_load_n(&state,__ATOMIC_ACQUIRE)==2)return true;
    if(OSKextLoadKextWithIdentifier("com.apple.iokit.IOSurface")!=kOSReturnSuccess ||
       OSKextLoadKextWithIdentifier("com.apple.iokit.IOMobileGraphicsFamily")!=kOSReturnSuccess)return false;
    auto *match=IOService::nameMatching("IOCoreSurfaceRoot");
    auto *surface=match?IOService::waitForMatchingService(match,5000000000ULL):nullptr;
    OSSafeReleaseNULL(match);
    if(!surface)return false;
    surface->release();
    auto *name=OSSymbol::withCString("IOMobileFramebufferLegacy");
    const auto *meta=name?OSMetaClass::getMetaClassWithName(name):nullptr;
    OSSafeReleaseNULL(name);
    if(!meta || meta->getClassSize()!=0x19c0)return false;
    unsigned expected=0;
    if(!__atomic_compare_exchange_n(&state,&expected,1u,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
        return expected==2;
    void *handle=OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if(!handle) {__atomic_store_n(&state,0u,__ATOMIC_RELEASE);return false;}
    plr_legacy_init();
    const bool ok=OSMetaClass::postModLoad(handle)==kOSReturnSuccess;
    __atomic_store_n(&state,ok?2u:3u,__ATOMIC_RELEASE);
    return ok;
}
}
IOReturn plrpanel::startLegacy(const ScanLease &lease,IOService **provider,IOService **display) {
    if(!provider || !display || provider==display)return kIOReturnBadArgument;
    *provider=nullptr;
    *display=nullptr;
    if(!lease.cpuComplete || !lease.resource || lease.resource->isInactive())return kIOReturnNotReady;
    if(!setting("offline-legacy-phase",4) || !setting("offline-legacy-register",1) ||
       !setting("offline-legacy-gop",1) || !setting("offline-legacy-pm",1) ||
       !setting("offline-legacy-validate",1))return kIOReturnUnsupported;
    if(!initializeFamily())return kIOReturnNotReady;
    IOService *node=nullptr;
    const auto status=createScanout(lease,&node);
    if(status!=kIOReturnSuccess)return status;
    // Force matching to finish on this worker before exposing the framebuffer.
    node->registerService(kIOServiceSynchronous);
    auto *cat=OSSymbol::withCString("plr-display");
    auto *port=cat?node->copyClientWithCategory(cat):nullptr;
    OSSafeReleaseNULL(cat);
    const bool ready=port && port->metaCast("PlrFramePort") && !port->isInactive() &&
        port->getProvider()==node && node->isOpen(port);
    auto *driver=ready?native_legacy_display_allocate():nullptr;
    SInt32 score=0;
    const char *step=ready?"allocate":"frame-port";
    bool matched=false;
    if(driver && driver->metaCast("IOMobileFramebufferLegacy") && driver->init()) {
        step="probe-attach";
        if(driver->attach(port)) {
            step="probe";
            matched=driver->probe(port,&score)==driver;
            driver->detach(port);
            if(matched)step="start-attach";
        }
    }
    if(matched && driver->attach(port)) {
        step="family-start";
        if(driver->start(port)) {
            *provider=node;
            *display=driver;
            driver->registerService();
            port->release();
            return kIOReturnSuccess;
        }
        driver->detach(port);
    }
    OSSafeReleaseNULL(port);
    IOLog("PLR display failed at %s\n",step);
    OSSafeReleaseNULL(driver);
    node->terminate(kIOServiceSynchronous);
    node->release();
    return kIOReturnNotReady;
}
