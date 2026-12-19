// SPDX-License-Identifier: BSD-2-Clause-Patent
// PLR110 adaptation of zhangxucheng018/UniXNU-ace6t-ios27 a92ee1d8,
// board/package/Ace6tBattery.cpp. No charger commands, no GLINK or persistent state.
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/pwr_mgt/IOPMPowerSource.h>
#include <libkern/OSKextLib.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>

#include "PlrGaugeBus.hpp"

extern kmod_info_t g_kernel_kmod_info;
extern "C" void plr_battery_init_class(void) __asm__("__GLOBAL__sub_I_PlrBattery.cpp");

namespace {
// The live PLR110 tree assigns TLMM GPIO 68/69 to the AP's fuel gauge at 0x55.
// Use GPIO open drain because the QUP serial engine needs its own firmware.
constexpr uint64_t kSdaRegister = 0x0f144000;
constexpr uint64_t kSclRegister = 0x0f145000;
constexpr uint8_t kGaugeAddress = 0x55;
constexpr unsigned kRefreshMs = 5000;
constexpr unsigned kMaxBackoffMs = 60000;
constexpr unsigned kDesignCapacityMah = 8300;

// Standard word commands used by OnePlus's NFG8011B/BQ27541 driver.
enum GaugeRegister : uint8_t {
    Temperature = 0x06, Voltage = 0x08, Flags = 0x0a,
    Remaining = 0x10, Full = 0x12, AverageCurrent = 0x14,
    Cycles = 0x2a, Charge = 0x2c,
};

struct GaugeReading {
    uint16_t temperature, voltage, flags, remaining, full, current;
    uint16_t cycles, charge;
};

class FuelGaugeBus {
    Ace6tI2c::Ace6tGpioI2c bus;

    bool readTransfer(uint8_t reg, uint16_t &value) const {
        uint8_t bytes[2];
        if (!bus.readRegister(kGaugeAddress, reg, bytes)) return false;
        value = static_cast<uint16_t>(bytes[0] | (bytes[1] << 8));
        return true;
    }

public:
    bool open() { return bus.open(kSdaRegister, kSclRegister); }
    void close() { bus.close(); }
    bool readWord(uint8_t reg, uint16_t &value) const {
        if (readTransfer(reg, value)) return true;
        // The stock gauge driver also gives a NACKed word a fresh transaction.
        for (unsigned retry = 0; retry < 3; ++retry) {
            IOSleep(2);
            if (readTransfer(reg, value)) return true;
        }
        return false;
    }

    bool read(GaugeReading &reading, unsigned &failed) const {
        const struct { GaugeRegister address; uint16_t &value; } words[] = {
            {Temperature, reading.temperature}, {Voltage, reading.voltage}, {Flags, reading.flags},
            {Remaining, reading.remaining}, {Full, reading.full}, {AverageCurrent, reading.current},
            {Cycles, reading.cycles}, {Charge, reading.charge},
        };
        for (const auto &word : words) {
            if (!readWord(word.address, word.value)) {
                failed = word.address;
                return false;
            }
        }
        failed = 0; // Complete transaction but implausible or unavailable data.
        return reading.charge <= 100 && reading.voltage >= 2000 && reading.voltage <= 5500 &&
            reading.temperature >= 2000 && reading.temperature <= 4000 && reading.flags != UINT16_MAX &&
            reading.remaining != UINT16_MAX && reading.full != 0 && reading.full != UINT16_MAX;
    }
};
} // namespace

class PlrBattery : public IOPMPowerSource {
    OSDeclareDefaultStructors(PlrBattery)
    FuelGaugeBus gauge;
    IOWorkLoop *loop = nullptr;
    IOTimerEventSource *timer = nullptr;
    bool timerAdded = false;
    bool published = false;
    unsigned samples = 0, errors = 0, previous = UINT32_MAX;

    void setPowerProperty(const char *name, OSObject *value) {
        const OSSymbol *key = OSSymbol::withCString(name);
        if (key && value) setPSProperty(key, value);
        OSSafeReleaseNULL(key);
    }

    void setNumber(const char *name, uint32_t value) {
        OSNumber *number = OSNumber::withNumber(value, 32);
        setPowerProperty(name, number);
        OSSafeReleaseNULL(number);
    }

    void refresh() {
        GaugeReading reading{};
        unsigned failed = UINT32_MAX;
        const bool ok = gauge.open() && gauge.read(reading, failed);
        // Restore the two original TLMM configurations before touching IOKit,
        // including on NACK or invalid telemetry.
        gauge.close();
        if (!ok) {
            if (++errors == 1 || errors % 12 == 0)
                IOLog("PLR battery read failed reg=%x errors=%u samples=%u\n", failed, errors, samples);
            return;
        }
        const int current = static_cast<int16_t>(reading.current);
        // Do not infer USB attachment, battery life or adapter capabilities
        // from signed cell current. They need a real PMIC power reply.
        setBatteryInstalled(true);
        setCurrentCapacity(reading.charge);
        setMaxCapacity(100);
        setVoltage(reading.voltage);
        setAmperage(current);
        if (reading.cycles != UINT16_MAX) setCycleCount(reading.cycles);
        setNumber("Temperature", (static_cast<int>(reading.temperature) - 2731) * 10);
        setNumber("AppleRawCurrentCapacity", reading.remaining);
        setNumber("AppleRawMaxCapacity", reading.full);
        setNumber("DesignCapacity", kDesignCapacityMah);
        setPowerProperty("FullyCharged", (reading.flags & (1u << 9)) ? kOSBooleanTrue : kOSBooleanFalse);
        setNumber("InstantAmperage", current);

        updateStatus();
        if (!published) {
            registerService(kIOServiceSynchronous);
            published = true;
        }
        ++samples;
        if (errors || samples == 2 || reading.charge != previous || samples % 60 == 0)
            IOLog("PLR battery n=%u soc=%u mV=%u mA=%d dK=%u remaining=%u full=%u flags=%x\n",
                samples, reading.charge, reading.voltage, current, reading.temperature,
                reading.remaining, reading.full, reading.flags);
        previous = reading.charge;
        errors = 0;
    }

    static void timerFired(OSObject *owner, IOTimerEventSource *sender) {
        auto *self = static_cast<PlrBattery *>(owner);
        self->refresh();
        unsigned delay = kRefreshMs;
        if (self->errors) {
            const unsigned shift = self->errors > 4 ? 4 : self->errors;
            delay = kRefreshMs << shift;
            if (delay > kMaxBackoffMs) delay = kMaxBackoffMs;
        }
        sender->setTimeoutMS(delay);
    }

    void close() {
        if (timerAdded) {
            timer->cancelTimeout();
            loop->removeEventSource(timer);
            timerAdded = false;
        }
        OSSafeReleaseNULL(timer);
        OSSafeReleaseNULL(loop);
        gauge.close();
    }

public:
    bool start(IOService *provider) override {
        if (!IOPMPowerSource::start(provider)) return false;
        loop = IOWorkLoop::workLoop();
        timer = IOTimerEventSource::timerEventSource(this, &PlrBattery::timerFired);
        if (!loop || !timer || loop->addEventSource(timer) != kIOReturnSuccess) return false;
        timerAdded = true;
        return timer->setTimeoutMS(1) == kIOReturnSuccess;
    }

    void stop(IOService *provider) override {
        close();
        IOPMPowerSource::stop(provider);
    }

    void free() override {
        close();
        IOPMPowerSource::free();
    }
};
OSDefineMetaClassAndStructors(PlrBattery, IOPMPowerSource)

extern "C" void plr_battery_probe(void) {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("ace6t-battery", &enabled, sizeof(enabled)) || enabled != 1) return;

    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) { IOLog("PLR battery class unavailable\n"); return; }
    plr_battery_init_class();
    if (OSMetaClass::postModLoad(handle)) { IOLog("PLR battery class registration failed\n"); return; }

    IOService *platform = IOService::getPlatform();
    PlrBattery *battery = OSTypeAlloc(PlrBattery);
    const bool attached = platform && battery && battery->init() && battery->attach(platform);
    const bool started = attached && battery->start(platform);
    if (attached && !started) {
        battery->stop(platform);
        battery->detach(platform);
    }
    IOLog("PLR battery polling=%u\n", unsigned(started));
    OSSafeReleaseNULL(battery);
}
