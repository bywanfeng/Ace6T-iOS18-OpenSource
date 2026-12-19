// SPDX-License-Identifier: BSD-2-Clause-Patent
// PLR110 uses the v8 access pattern in Ace6tTouchDma.cpp and PeripheralIO.h,
// not the Nuwa v7 arbiter. EE0 has independent observer and write windows.
#include "PlrFlash.h"

namespace {
constexpr uint32_t kArbiter = 0x80000001;
constexpr uint32_t kFlashPPID = 0x1ee;
constexpr unsigned kAPIDLimit = 1024;
bool complete(const Ace6tIoWindow &window) {
    for (unsigned i = 0; i < 1000; ++i) {
        const uint32_t status = window.read(8) & 0xf;
        if (status) return status == 1;
        IODelay(1);
    }
    return false;
}
}

bool PlrFlash::owned() const {
    return core.read(0) == kArbiter && apid < kAPIDLimit &&
        apid < (core.read(4) & 0x1fff) && (mapping.read(4 * apid) & 0x1fff) == kFlashPPID &&
        (owner.read(4 * apid) & 7) == 0;
}

bool PlrFlash::read(uint8_t reg, uint8_t &value) const {
    if (!observer.bytes || !owned()) return false;
    observer.write(0, (1u << 27) | (uint32_t(reg) << 4));
    if (!complete(observer)) return false;
    value = uint8_t(observer.read(0x18));
    return true;
}

bool PlrFlash::write(uint8_t reg, uint8_t value) const {
    if (!verified || !channel.bytes || !owned()) return false;
    channel.write(0x10, value);
    channel.write(0, uint32_t(reg) << 4);
    return complete(channel);
}

bool PlrFlash::probe(bool allowWrites) {
    if (!core.open(0x0c400000, 0x3000) || core.read(0) != kArbiter ||
        !mapping.open(0x0c403000, 0x8000) || !owner.open(0x0c42a000, 0x8000)) return false;
    const unsigned count = core.read(4) & 0x1fff;
    bool found = false;
    for (unsigned n = 0; n < count; ++n) {
        if ((mapping.read(4 * n) & 0x1fff) != kFlashPPID || (owner.read(4 * n) & 7)) continue;
        if (found || n >= kAPIDLimit) return false;
        found = true;
        apid = n;
    }
    if (!found || !owned() || !observer.open(0x0c4c0000ull + apid * 0x20, 0x20)) return false;
    const bool idle = PlrTorch::idle(*this);
    IOLog("PLR torch PM8550 APID=%u idle=%u optIn=%u\n", apid, unsigned(idle), unsigned(allowWrites));
    // A stock build only issues observer reads. Never exercise the LEDs at boot.
    if (!idle || !allowWrites || !channel.open(0x0c900000ull + apid * 0x200, 0x200)) return false;
    verified = true;
    return true;
}
