// SPDX-License-Identifier: BSD-2-Clause-Patent
// CoreBrightness service adapted from Nuwa AppleARMBacklight.cpp for the AA607.
#include <IOKit/IOService.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSNumber.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include "Ace6tSmemBus.h"
#include "PlrPanelDbv.hpp"

extern kmod_info_t g_kernel_kmod_info;
extern "C" void plr_backlight_init(void) __asm__("__GLOBAL__sub_I_PlrBacklight.cpp");
extern "C" void proc_selfname(char *, int);

class PlrBacklight : public IOService {
    OSDeclareDefaultStructors(PlrBacklight)
    const OSMetaClass *apple = nullptr;
    Ace6tIoWindow dsi, cc;
    IOWorkLoop *loop = nullptr;
    IOTimerEventSource *timer = nullptr;
    bool installed = false;
    uint32_t wanted = 0, sent = 0, errors = 0, updates = 0;
    bool unhealthy = false;
    static constexpr uint32_t kMinNits = 2, kMidNits = 155, kMaxNits = 800;
    static uint32_t maxLevel() { return plrpanel::MaxDbv; }

    static void apply(OSObject *owner, IOTimerEventSource *sender) {
        auto *self = static_cast<PlrBacklight *>(owner);
        const auto dbv = __atomic_load_n(&self->wanted, __ATOMIC_ACQUIRE);
        if (!dbv || dbv == self->sent || __atomic_load_n(&self->unhealthy, __ATOMIC_ACQUIRE)) return;
        auto result = plrpanel::brightness(self->dsi, self->cc, dbv, [](unsigned us){ IODelay(us); });
        if (result != plrpanel::Done) {
            const bool stop = ++self->errors >= 3 || result == plrpanel::InFlight || result == plrpanel::NoLink;
            IOLog("PLR backlight dbv=%u rc=%u failures=%u disabled=%u\n",
                  dbv, unsigned(result), self->errors, unsigned(stop));
            if (stop) __atomic_store_n(&self->unhealthy, true, __ATOMIC_RELEASE);
            else sender->setTimeoutMS(32);
            return;
        }
        self->sent = dbv;
        self->errors = 0;
        self->publish(dbv);
        if (++self->updates <= 4 || !(self->updates & 127))
            IOLog("PLR backlight DCS51 dbv=%u updates=%u\n", dbv, self->updates);
    }
    void publish(uint32_t value) {
        const uint32_t top = maxLevel();
        OSDictionary *brightness = OSDictionary::withCapacity(3), *milliNits = OSDictionary::withCapacity(3), *parameters = OSDictionary::withCapacity(2);
        OSNumber *min = OSNumber::withNumber(0ULL, 32), *max = OSNumber::withNumber(top, 32), *current = OSNumber::withNumber(value, 32);
        OSNumber *minMilli = OSNumber::withNumber(kMinNits * 1000ULL, 32), *maxMilli = OSNumber::withNumber(kMaxNits * 1000ULL, 32);
        OSNumber *currentMilli = OSNumber::withNumber((uint64_t)value * kMaxNits * 1000 / top, 32);
        if (brightness && milliNits && parameters && min && max && current && minMilli && maxMilli && currentMilli) {
            brightness->setObject("min", min); brightness->setObject("max", max); brightness->setObject("value", current);
            milliNits->setObject("min", minMilli); milliNits->setObject("max", maxMilli); milliNits->setObject("value", currentMilli);
            parameters->setObject("brightness", brightness);
            // BrightnessControl takes the nits range and the current nits from here on iPadOS 27.
            parameters->setObject("BrightnessMilliNits", milliNits);
            setProperty("IODisplayParameters", parameters);
        }
        OSSafeReleaseNULL(min); OSSafeReleaseNULL(max); OSSafeReleaseNULL(current); OSSafeReleaseNULL(minMilli); OSSafeReleaseNULL(maxMilli);
        OSSafeReleaseNULL(currentMilli); OSSafeReleaseNULL(brightness); OSSafeReleaseNULL(milliNits); OSSafeReleaseNULL(parameters);
    }
    // CoreBrightness's Display.m fails without a marketing table (equally spaced slider samples, signed 16.16 nits), and without calibration
    // parameters it reads that table before loading it. Both describe the same range as BrightnessMilliNits. BrightnessControl takes the
    // product luminances from their own properties, not from the calibration dictionary: at zero the table rescales to infinity and every
    // slider position means the maximum.
    void publishCalibration() {
        const int32_t table[] = {(int32_t)(kMinNits << 16), (int32_t)(kMidNits << 16), (int32_t)(kMaxNits << 16)};
        if (OSData *marketing = OSData::withBytes(table, sizeof table)) {
            setProperty("backlight-marketing-table", marketing);
            marketing->release();
        }
        // LmaxProduct is read as 4 bytes of 16.16. LmidProduct and LminProduct take a number as it is; as data they would be read as a float.
        if (OSData *value = OSData::withBytes(&table[2], sizeof table[2])) {
            setProperty("LmaxProduct", value);
            value->release();
        }
        const struct {const char *key; uint32_t nits;} products[] = {{"LminProduct", kMinNits}, {"LmidProduct", kMidNits}};
        for (const auto &product : products) {
            if (OSNumber *value = OSNumber::withNumber(product.nits, 32)) {
                setProperty(product.key, value);
                value->release();
            }
        }
        OSDictionary *calibration = OSDictionary::withCapacity(9);
        if (!calibration) return;
        constexpr uint32_t kMidCurrent = 10, kMaxCurrent = 20;
        const struct {const char *key; uint32_t value;} fields[] = {
            {"current-for-max-backlight", kMaxCurrent},
            {"current-for-mid-backlight", kMidCurrent},
            {"hardware-max-current-limit", kMaxCurrent},
            {"lMinProduct", kMinNits}, {"lMidProduct", kMidNits}, {"lMaxProduct", kMaxNits},
            {"lMinPanel", kMinNits}, {"lMidPanel", kMidNits}, {"lMaxPanel", kMaxNits},
        };
        for (const auto &field : fields) {
            if (OSNumber *number = OSNumber::withNumber((uint64_t)field.value << 16, 32)) {
                calibration->setObject(field.key, number);
                number->release();
            }
        }
        setProperty("backlight-calibration-parameters", calibration);
        calibration->release();
    }
public:
    bool start(IOService *provider) override {
        if (!IOService::start(provider)) return false;
        const OSSymbol *key = OSSymbol::withCString("AppleARMBacklight");
        const OSMetaClass *cls = key ? OSMetaClass::getMetaClassWithName(key) : nullptr;
        OSSafeReleaseNULL(key);
        if (!cls || !dsi.open(0x09ac0000, 0x1000) || !cc.open(0x09bb1000, 0x1000)) return false;
        loop = IOWorkLoop::workLoop();
        timer = IOTimerEventSource::timerEventSource(this, &PlrBacklight::apply);
        if (!loop || !timer || loop->addEventSource(timer) != kIOReturnSuccess) return false;
        installed = true;
        publishCalibration();
        publish(1638);
        setProperty("NativeSandboxGrantProcess", "backboardd");
        __atomic_store_n(&apple, cls, __ATOMIC_RELEASE);
        setProperty("backlight-control", true);
        const uint8_t force = 1;
        setProperty("force-brightness-control", (void *)&force, sizeof(force));
        registerService();
        return true;
    }
    IOReturn setProperties(OSObject *properties) override {
        char name[32] = {};
        proc_selfname(name, sizeof(name));
        if (strcmp(name, "backboardd")) return kIOReturnNotPermitted;
        if (__atomic_load_n(&unhealthy, __ATOMIC_ACQUIRE)) return kIOReturnOffline;
        auto *dict = OSDynamicCast(OSDictionary, properties);
        if (!dict) return kIOReturnBadArgument;
        auto *inner = OSDynamicCast(OSDictionary, dict->getObject("IODisplayParameters"));
        auto number = [&](const char *key) {
            auto *raw = dict->getObject(key);
            if (!raw && inner) raw = inner->getObject(key);
            if (auto *value = OSDynamicCast(OSDictionary, raw)) raw = value->getObject("value");
            return OSDynamicCast(OSNumber, raw);
        };
        uint64_t target;
        if (auto *nits = number("brightness-nits"))
            target = uint64_t(nits->unsigned32BitValue()) * maxLevel() / (kMaxNits << 16);
        else if (auto *mn = number("BrightnessMilliNits"))
            target = uint64_t(mn->unsigned32BitValue()) * maxLevel() / (kMaxNits * 1000u);
        else if (auto *level = number("brightness"))
            target = level->unsigned32BitValue();
        else return kIOReturnUnsupported;
        // Do not take ownership of blanking or high-brightness mode.
        uint32_t value = target > maxLevel() ? maxLevel() : target ? uint32_t(target) : 1u;
        __atomic_store_n(&wanted, value, __ATOMIC_RELEASE);
        return timer->setTimeoutMS(1);
    }
    void stop(IOService *provider) override {
        if (installed) {
            timer->cancelTimeout();
            loop->removeEventSource(timer);
            installed = false;
        }
        OSSafeReleaseNULL(timer);
        OSSafeReleaseNULL(loop);
        IOService::stop(provider);
    }
};

PlrBacklight::MetaClass PlrBacklight::gMetaClass;
const OSMetaClass *const PlrBacklight::metaClass = &PlrBacklight::gMetaClass;
const OSMetaClass *const PlrBacklight::superClass = &IOService::gMetaClass;
PlrBacklight::PlrBacklight(const OSMetaClass *meta) : IOService(meta) {}
PlrBacklight::~PlrBacklight() {}
const OSMetaClass *PlrBacklight::getMetaClass() const {
    auto *cls = __atomic_load_n(&apple, __ATOMIC_ACQUIRE);
    return cls ? cls : &gMetaClass;
}
OSMetaClassConstructorInit(PlrBacklight, IOService, )
OSDefineDefaultStructors(PlrBacklight, IOService)

extern "C" void plr_backlight_probe(void) {
    unsigned enable = 0;
    if (!PE_parse_boot_argn("plr-backlight", &enable, sizeof(enable)) || enable != 1) return;
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) return;
    plr_backlight_init();
    if (OSMetaClass::postModLoad(handle)) return;
    auto *service = OSTypeAlloc(PlrBacklight);
    auto *platform = IOService::getPlatform();
    bool attached = platform && service && service->init() && service->attach(platform);
    bool ready = attached && service->start(platform);
    if (attached && !ready) {
        service->stop(platform);
        service->detach(platform);
    }
    IOLog("PLR backlight AppleARMBacklight ready=%u\n", unsigned(ready));
    OSSafeReleaseNULL(service);
}
