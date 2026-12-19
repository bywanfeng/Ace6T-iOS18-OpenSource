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

#include "Ace6tPmicPower.h"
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
    TimeToEmpty = 0x16, TimeToFull = 0x18, Cycles = 0x2a, Charge = 0x2c,
};

// Qualcomm returns the Linux power_supply_status enum for BATT_STATUS.
enum PmicChargeStatus : uint32_t { ChargingFromPmic = 1, FullFromPmic = 4 };

uint32_t adapterFamily(uint32_t type) {
    constexpr int32_t families[] = {kIOPSFamilyCodeUSBUnknown, kIOPSFamilyCodeUSBHost,
        kIOPSFamilyCodeUSBChargingPortDedicated, kIOPSFamilyCodeUSBChargingPortDownstream,
        kIOPSFamilyCodeUSBChargingPort, kIOPSFamilyCodeUSBCTypeC, kIOPSFamilyCodeUSBCPD,
        kIOPSFamilyCodeUSBCPD, kIOPSFamilyCodeUSBCPD, kIOPSFamilyCodeUSBCBrick};
    return static_cast<uint32_t>(type < sizeof(families) / sizeof(families[0]) ?
        families[type] : kIOPSFamilyCodeUSBUnknown);
}

struct GaugeReading {
    uint16_t temperature, voltage, flags, remaining, full, current;
    uint16_t timeToEmpty, timeToFull, cycles, charge;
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
            {TimeToEmpty, reading.timeToEmpty}, {TimeToFull, reading.timeToFull},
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
    unsigned previousPower = UINT32_MAX;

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

    void publishAdapter(const Ace6tPmicPowerState &power, bool external) {
        OSDictionary *adapter = OSDictionary::withCapacity(4);
        if (!adapter) return;
        const struct { const char *key; uint32_t value; } fields[] = {
            {kIOPMPSAdapterDetailsFamilyKey, external ? adapterFamily(power.usbType) : 0u},
            {kIOPMPSAdapterDetailsVoltage, power.millivolts},
            {kIOPMPSAdapterDetailsAmperageKey, power.milliamps},
            {kIOPMPSAdapterDetailsWattsKey, static_cast<uint32_t>(
                (static_cast<uint64_t>(power.millivolts) * power.milliamps + 500000u) / 1000000u)},
        };
        const unsigned fieldCount = external ? sizeof(fields) / sizeof(fields[0]) : 1;
        for (unsigned index = 0; index < fieldCount; ++index) {
            const auto &field = fields[index];
            auto *value = OSNumber::withNumber(field.value, 32);
            if (value) adapter->setObject(field.key, value);
            OSSafeReleaseNULL(value);
        }
        setPowerProperty(kIOPMPSAdapterDetailsKey, adapter);
        adapter->release();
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
        const auto power = ace6t_pmic_power_state();
        const bool external = power.valid ? power.online : current > 0;
        const bool full = power.chargeStatus == FullFromPmic || (reading.flags & (1u << 9)) != 0 ||
            (external && reading.charge == 100 && current <= 0);
        // Power management consumes charge mode and the gauge's full state independently.
        const bool charging = external && (power.chargeStatus ? power.chargeStatus == ChargingFromPmic : current > 0);
        setBatteryInstalled(true);
        setExternalConnected(external);
        setExternalChargeCapable(external);
        // 22G100 powerd also reads the raw USB state. A current-sign estimate
        // cannot distinguish a weak connected adapter from a disconnected one.
        if (power.valid) {
            setPowerProperty("AppleRawExternalConnected",
                power.online ? kOSBooleanTrue : kOSBooleanFalse);
        } else if (properties->getObject("AppleRawExternalConnected")) {
            // updateStatus() copies changed properties but never deletes old keys.
            properties->removeObject("AppleRawExternalConnected");
            removeProperty("AppleRawExternalConnected");
            settingsChangedSinceUpdate = true;
        }
        setIsCharging(charging);
        setCurrentCapacity(reading.charge);
        setMaxCapacity(100);
        setVoltage(reading.voltage);
        setAmperage(current);
        if (reading.cycles != UINT16_MAX) setCycleCount(reading.cycles);
        setTimeRemaining(external && full ? 0 : charging ? reading.timeToFull : reading.timeToEmpty);
        setNumber("Temperature", (static_cast<int>(reading.temperature) - 2731) * 10);
        setNumber("AppleRawCurrentCapacity", reading.remaining);
        setNumber("AppleRawMaxCapacity", reading.full);
        // Same measured full-charge capacity (mAh) as Nuwa's ShengBattery.
        setNumber("NominalChargeCapacity", reading.full);
        setNumber("DesignCapacity", kDesignCapacityMah);
        setPowerProperty("FullyCharged", full ? kOSBooleanTrue : kOSBooleanFalse);
        setNumber("InstantAmperage", current);
        publishAdapter(power, external);

        updateStatus();
        if (!published) {
            registerService(kIOServiceSynchronous);
            published = true;
        }
        ++samples;
        const unsigned powerState = unsigned(power.valid) | (unsigned(external) << 1) |
            (unsigned(charging) << 2);
        if (errors || samples == 2 || reading.charge != previous ||
            powerState != previousPower || samples % 60 == 0) {
            // Verify the public IORegistry properties, not just the gauge values.
            auto *nominal = OSDynamicCast(OSNumber, getProperty("NominalChargeCapacity"));
            const auto *raw = getProperty("AppleRawExternalConnected");
            IOLog("PLR battery n=%u soc=%u mV=%u mA=%d dK=%u remaining=%u full=%u flags=%x ext=%u chg=%u pmic=%u/%u/%umV/%umA ncc=%u rawext=%d\n",
                samples, reading.charge, reading.voltage, current, reading.temperature,
                reading.remaining, reading.full, reading.flags, unsigned(external), unsigned(charging),
                unsigned(power.valid), power.chargeStatus, power.millivolts, power.milliamps,
                nominal ? nominal->unsigned32BitValue() : 0u,
                raw == kOSBooleanTrue ? 1 : raw == kOSBooleanFalse ? 0 : -1);
        }
        previous = reading.charge;
        previousPower = powerState;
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
        ace6t_pmic_power_start();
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
