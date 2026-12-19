// SPDX-License-Identifier: BSD-2-Clause-Patent
// PLR110 adaptation of UniXNU-ace6t-ios27 a92ee1d8 board/package/Ace6tButtons.cpp.
// Read-only SPMI observer polling PMK8550 PON (0x013) and PM8550 GPIO6 (0x18d).
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <pexpert/pexpert.h>

#include "PeripheralIO.h"
#include "PlrTouchDevice.hpp"

namespace {
constexpr uint32_t Pmk8550Pon = 0x013; // SID 0, PON_HLOS at 0x1300
constexpr uint32_t Pm8550Gpio6 = 0x18d; // SID 1, GPIO6 at 0x8d00
constexpr uint8_t RealtimeStatus = 0x10;
constexpr uint32_t Power = 1u << 1;
constexpr uint32_t VolumeUp = 1u << 2;
constexpr uint32_t VolumeDown = 1u << 3;
constexpr unsigned SampleMs = 8;
constexpr unsigned StableSamples = 4;

struct Registers {
    IOMemoryMap *mapping = nullptr;
    bool open(uint64_t address, uint32_t bytes) {
        IODeviceMemory *memory = IODeviceMemory::withRange(address, bytes);
        mapping = memory ? memory->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
        OSSafeReleaseNULL(memory);
        return mapping && mapping->getVirtualAddress();
    }
    ~Registers() { OSSafeReleaseNULL(mapping); }
    volatile uint32_t *base() const {
        return reinterpret_cast<volatile uint32_t *>(mapping->getVirtualAddress());
    }
};

static IOMemoryMap *observerMapping;
static IOTimerEventSource *timer;
static void (*reportButtons)(void *, uint32_t);
static int ponApid, gpioApid;
static uint32_t pressed;
static bool firstSample;

struct Debounce {
    unsigned samples = 0;
    void update(uint32_t key, bool valid, bool down) {
        if (!valid || down == ((pressed & key) != 0)) {
            samples = 0;
        } else if (++samples == StableSamples) {
            pressed ^= key;
            samples = 0;
        }
    }
};

static Debounce power, volumeUp, volumeDown;

static uint32_t readObserver(void *context, uint32_t offset) {
    return static_cast<volatile uint32_t *>(context)[offset / 4];
}
static void writeObserver(void *context, uint32_t offset, uint32_t command) {
    static_cast<volatile uint32_t *>(context)[offset / 4] = command;
    __asm__ volatile("dsb sy" ::: "memory");
}
static void delayObserver(void *, unsigned us) { IODelay(us); }

static void poll(OSObject *owner, IOTimerEventSource *source) {
    peripheral_io observer = {
        reinterpret_cast<void *>(observerMapping->getVirtualAddress()),
        readObserver, writeObserver, delayObserver,
    };
    uint8_t pon = 0, gpio = 0;
    const int ponStatus = ponApid >= 0 ? spmi_read8(&observer, 0, ponApid, RealtimeStatus, &pon) : -19;
    const int gpioStatus = gpioApid >= 0 ? spmi_read8(&observer, 0, gpioApid, RealtimeStatus, &gpio) : -19;
    if (firstSample) {
        IOLog("ACE6T_BUTTONS: first sample PON=%#x (%d) GPIO6=%#x (%d)\n",
              pon, ponStatus, gpio, gpioStatus);
        firstSample = false;
    }
    const uint32_t previous = pressed;
    power.update(Power, ponStatus == 0, (pon & 0x80) != 0);
    volumeUp.update(VolumeUp, ponStatus == 0, (pon & 0x40) != 0);
    volumeDown.update(VolumeDown, gpioStatus == 0, (gpio & 0x01) == 0);
    if (pressed != previous) {
        IOLog("ACE6T_BUTTONS: held=%#x changed=%#x\n", pressed, previous ^ pressed);
        reportButtons(owner, pressed);
    }
    source->setTimeoutMS(SampleMs);
}
}

void ace6t_buttons_start(OSObject *owner, IOWorkLoop *loop,
                         void (*sink)(void *, uint32_t)) {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("ace6t-buttons", &enabled, sizeof(enabled)) || enabled != 1) return;

    Registers core, channels, owners, observer;
    if (!core.open(0xc400000, 0x3000) || !channels.open(0xc403000, 0x8000) ||
        !owners.open(0xc42a000, 0x8000) || !observer.open(0xc4c0000, 0x8000)) {
        IOLog("ACE6T_BUTTONS: cannot map SPMI arbiter\n");
        return;
    }

    ponApid = gpioApid = -1;
    const uint32_t version = core.base()[0];
    const unsigned count = core.base()[1] & 0x1fff;
    if (version >= 0x80000000u) {
        for (unsigned apid = 0; apid < count && apid < 1024; ++apid) {
            if (owners.base()[apid] & 7u) continue; // APPS EE is 0.
            const uint32_t peripheral = channels.base()[apid] & 0x1fffu;
            if (peripheral == Pmk8550Pon) ponApid = static_cast<int>(apid);
            if (peripheral == Pm8550Gpio6) gpioApid = static_cast<int>(apid);
        }
    }
    IOLog("ACE6T_BUTTONS: arbiter=%#x PON APID=%d GPIO6 APID=%d\n", version, ponApid, gpioApid);
    if (ponApid < 0 && gpioApid < 0) return;

    timer = IOTimerEventSource::timerEventSource(owner, poll);
    if (!timer || loop->addEventSource(timer) != kIOReturnSuccess) {
        OSSafeReleaseNULL(timer);
        return;
    }
    observerMapping = observer.mapping;
    observerMapping->retain();
    reportButtons = sink;
    pressed = 0;
    firstSample = true;
    power = volumeUp = volumeDown = {};
    timer->setTimeoutMS(SampleMs);
}

void ace6t_buttons_stop(IOWorkLoop *loop) {
    if (!timer) return;
    loop->removeEventSource(timer);
    timer->cancelTimeout();
    OSSafeReleaseNULL(timer);
    OSSafeReleaseNULL(observerMapping);
}
