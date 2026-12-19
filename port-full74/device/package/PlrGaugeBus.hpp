// SPDX-License-Identifier: BSD-2-Clause-Patent
// PLR110 adaptation of zhangxucheng018/UniXNU-ace6t-ios27 a92ee1d8,
// board/package/Ace6tGpioI2c.h. This port never sends a gauge write command.
#pragma once
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>

namespace Ace6tI2c {

class OpenDrainPin {
    static constexpr uint32_t kOutputEnable = 1u << 9;
    static constexpr uint32_t kEgpioPresent = 1u << 11;
    static constexpr uint32_t kEgpioApps = 1u << 12;
    IOMemoryMap *mapping = nullptr;
    volatile uint32_t *gpio = nullptr;
    uint32_t originalConfig = 0, originalOutput = 0, config = 0;
public:
    bool prepare(uint64_t address) {
        IODeviceMemory *memory = IODeviceMemory::withRange(address, 0x1000);
        mapping = memory ? memory->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
        OSSafeReleaseNULL(memory);
        if (!mapping || !mapping->getVirtualAddress() || mapping->getLength()!=0x1000 ||
            mapping->getPhysicalAddress()!=address) return false;
        gpio = reinterpret_cast<volatile uint32_t *>(mapping->getVirtualAddress());
        originalConfig = gpio[0];
        const uint32_t io = gpio[1];
        originalOutput = io & 2u;
        // The board has a single AP owner for SE17. Never take an active
        // GPIO output, a stuck-low bus or inaccessible TLMM registers.
        return originalConfig != UINT32_MAX && io != UINT32_MAX && (io & 1u) &&
            ((originalConfig & 0x3cu) || !(originalConfig & kOutputEnable));
    }

    bool changed = false;
    void configure(bool pullUp) {
        changed = true;
        config = (originalConfig & ~0x3ffu) | (pullUp ? 3u : 0u);
        if (config & kEgpioPresent) config |= kEgpioApps;
        releaseLine(true);
        gpio[1] = 0; // The latch stays low; switching OE yields an open-drain output.
        __asm__ volatile("dsb oshst" ::: "memory");
    }

    void releaseLine(bool release) const {
        gpio[0] = config | (release ? 0 : kOutputEnable);
        __asm__ volatile("dsb oshst" ::: "memory");
    }

    bool isHigh() const { return (gpio[1] & 1u) != 0; }

    void close() {
        if (changed) {
            releaseLine(true);
            gpio[1] = originalOutput;
            gpio[0] = originalConfig;
            __asm__ volatile("dsb oshst" ::: "memory");
            changed = false;
        }
        gpio = nullptr;
        OSSafeReleaseNULL(mapping);
    }
};

class Ace6tGpioI2c {
    static constexpr unsigned kHalfPeriodUs = 8;
    OpenDrainPin data, clock;

    void clockLow() const {
        clock.releaseLine(false);
        // Hold SDA through the falling edge before setting up the next bit.
        IODelay(2);
    }

    bool clockHigh() const {
        clock.releaseLine(true);
        // I2C targets may stretch SCL while preparing the next byte.
        for (unsigned elapsed = 0; elapsed < 3000; elapsed += kHalfPeriodUs) {
            if (clock.isHigh()) { IODelay(kHalfPeriodUs); return true; }
            IODelay(kHalfPeriodUs);
        }
        return false;
    }

    bool start() const {
        data.releaseLine(true);
        IODelay(kHalfPeriodUs);
        if (!clockHigh() || !data.isHigh()) return false;
        data.releaseLine(false);
        IODelay(kHalfPeriodUs);
        clockLow();
        return true;
    }

    void stop() const {
        clockLow();
        data.releaseLine(false);
        IODelay(kHalfPeriodUs);
        clockHigh();
        data.releaseLine(true);
        IODelay(kHalfPeriodUs);
    }

    bool writeBit(bool bit) const {
        data.releaseLine(bit);
        IODelay(kHalfPeriodUs);
        const bool ready = clockHigh();
        clockLow();
        return ready;
    }

    bool readBit(bool &bit) const {
        data.releaseLine(true);
        IODelay(kHalfPeriodUs);
        const bool ready = clockHigh();
        bit = data.isHigh();
        clockLow();
        return ready;
    }

    bool send(uint8_t byte) const {
        for (unsigned mask = 0x80; mask; mask >>= 1) {
            if (!writeBit(byte & mask)) return false;
        }
        bool nack;
        return readBit(nack) && !nack;
    }

    bool receive(uint8_t &byte, bool last) const {
        byte = 0;
        for (unsigned bitIndex = 0; bitIndex < 8; ++bitIndex) {
            bool bit;
            if (!readBit(bit)) return false;
            byte = static_cast<uint8_t>((byte << 1) | bit);
        }
        return writeBit(last);
    }

public:
    bool open(uint64_t sda, uint64_t scl, bool pullUp = false) {
        if (!data.prepare(sda) || !clock.prepare(scl)) { close(); return false; }
        data.configure(pullUp);
        clock.configure(pullUp);
        IODelay(kHalfPeriodUs);
        if (idleLevels() != 3u) { close(); return false; }
        return true;
    }

    void close() { data.close(); clock.close(); }

    unsigned idleLevels() const { return data.isHigh() | (clock.isHigh() << 1); }

    bool readRegister(uint8_t address, uint8_t reg, uint8_t (&value)[2]) const {
        if (!start()) return false;
        const bool ok = send(address << 1) && send(reg) && start() &&
            send((address << 1) | 1) && receive(value[0], false) && receive(value[1], true);
        stop();
        return ok;
    }

};

} // namespace Ace6tI2c
