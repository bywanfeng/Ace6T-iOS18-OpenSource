// SPDX-License-Identifier: BSD-2-Clause-Patent
// Board glue for UniXNU/AppleKeyStoreState. Lifecycle follows Ace6tKeyStoreProbe
// and nuwa KeyStoreProbe. Only for the blank, digest-bound PLR RAM filesystem.
// No host key material, persistent identifier, passcode or SEP is used.
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <libkern/c++/OSSymbol.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include <sys/random.h>

namespace {
unsigned active, attempts, opens, calls, errors;
uint8_t bootSeed[32];
}

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
void plr_state_init(void) __asm__("__GLOBAL__sub_I_NativeKeyStoreEvents.cpp");
IOService *native_keyevents_allocate(void);

bool native_aks_state_enabled(void) {
    return __atomic_load_n(&active, __ATOMIC_ACQUIRE) != 0;
}

// MobileKeyBag's no-passcode state matches the unused RAM template.
uint32_t native_aks_lock_state(void) { return 3; }

size_t native_aks_device_id(uint8_t *out, size_t size) {
    if (!out || size < sizeof(bootSeed) || !native_aks_state_enabled()) return 0;
    memcpy(out, bootSeed, sizeof(bootSeed));
    return sizeof(bootSeed);
}

void native_keyevents_open_refused(void) {
    IOLog("PLR AKS inactive\n");
}
void native_aks_opened(void) {
    if (__atomic_add_fetch(&opens, 1u, __ATOMIC_RELAXED) == 1)
        IOLog("PLR AKS first open\n");
}
void native_aks_call(uint32_t selector, int32_t rc) {
    unsigned n = __atomic_add_fetch(&calls, 1u, __ATOMIC_RELAXED);
    unsigned failure = rc ? __atomic_add_fetch(&errors, 1u, __ATOMIC_RELAXED) : 0;
    if (n <= 8 || (failure && failure <= 4))
        IOLog("PLR AKS call=%u selector=%u rc=%x\n", n, selector, unsigned(rc));
}

// The caller has already authenticated the volume group and checked that
// both the Data provider and the empty keybag directory belong to this boot.
IOReturn plr_start_ram_state(void) {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("aks", &enabled, sizeof(enabled)) || enabled != 1 ||
        __atomic_exchange_n(&attempts, 1u, __ATOMIC_RELAXED)) return kIOReturnNotPermitted;
    auto *name = OSSymbol::withCString("AppleKeyStore");
    if (!name) return kIOReturnNoMemory;
    bool present = OSMetaClass::getMetaClassWithName(name) != nullptr;
    name->release();
    if (present) return kIOReturnExclusiveAccess;
    auto *provider = IOService::getResourceService();
    if (!provider) return kIOReturnNoDevice;
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) return kIOReturnError;
    plr_state_init();
    auto rc = OSMetaClass::postModLoad(handle);
    if (rc) return rc;
    IOService *service = native_keyevents_allocate();
    if (!service) return kIOReturnNoMemory;
    if (!service->init() || !service->attach(provider)) {
        service->release();
        return kIOReturnError;
    }
    // The public platform UUID seed is not a software wrapping secret.
    read_random(bootSeed, sizeof(bootSeed));
    __atomic_store_n(&active, 1u, __ATOMIC_RELEASE);
    if (!service->start(provider)) {
        __atomic_store_n(&active, 0u, __ATOMIC_RELEASE);
        bzero(bootSeed, sizeof(bootSeed));
        service->detach(provider);
        service->release();
        return kIOReturnError;
    }
    service->release(); // attached to IOResources for this boot
    return kIOReturnSuccess;
}
}
