// SPDX-License-Identifier: BSD-2-Clause-Patent
// PLR110 PM8550 mvflash 4ch. Register fields from Linux leds-qcom-flash.c.
// Access is serialized by the service workloop. Bus::write is ownership gated.
#pragma once
#include <stdint.h>

namespace PlrTorch {
constexpr unsigned kMaxMA = 300; // device/live.dts, 300000 uA shared by sources 1 and 4
constexpr unsigned kStepMA = 10; // two channels, 5 mA each
constexpr uint8_t kChannels = 0x09;
constexpr unsigned kDeadlineMS = 900;
constexpr uint8_t kTimer = 0x80 | 99; // independent PMIC limit, 100 x 10 ms

template<class Bus> bool masked(Bus &b, uint8_t reg, uint8_t mask, uint8_t value) {
    uint8_t prior = 0, readback = 0;
    if (!b.read(reg, prior)) return false;
    const uint8_t next = (prior & ~mask) | (value & mask);
    return b.write(reg, next) && b.read(reg, readback) && ((readback ^ next) & mask) == 0;
}

template<class Bus> bool matches(Bus &b) {
    uint8_t type = 0, subtype = 0;
    return b.read(4, type) && type == 0x18 && b.read(5, subtype) && subtype == 7;
}

template<class Bus> bool healthy(Bus &b) {
    uint8_t status = 0;
    return b.read(6, status) && !status && b.read(7, status) && !(status & 0x7f)
        && b.read(9, status) && !status;
}

template<class Bus> bool idle(Bus &b) {
    uint8_t state = 0;
    return matches(b) && healthy(b) && b.read(0x4e, state) && !(state & 0x0f)
        && b.read(0x46, state) && !(state & 0x80);
}

// Never short-circuit the independent shutdown steps on a transport error.
// Preserve reserved bits and leave module power alone if another channel came on.
template<class Bus> bool off(Bus &b) {
    bool ok = masked(b, 0x4e, kChannels, 0);
    uint8_t enabled = 0;
    if (b.read(0x4e, enabled) && !(enabled & 0x06)) {
        if (!masked(b, 0x46, 0x80, 0)) ok = false;
    } else ok = false;
    if (!masked(b, 0x4a, 0x7f, 0)) ok = false;
    if (!masked(b, 0x4d, 0x7f, 0)) ok = false;
    return ok;
}

template<class Bus> bool on(Bus &b, unsigned ma) {
    if (ma < kStepMA || ma > kMaxMA || ma % kStepMA || !idle(b)) return false;
    const uint8_t code = static_cast<uint8_t>(ma / kStepMA - 1);
    // No modification of the PMIC thermal thresholds. Enable channels last.
    if (masked(b, 0xed, 0x7f, kMaxMA / kStepMA - 1) &&
        masked(b, 0x49, kChannels, kChannels) &&
        masked(b, 0x3e, 0xff, kTimer) && masked(b, 0x41, 0xff, kTimer) &&
        masked(b, 0x42, 0x7f, code) && masked(b, 0x45, 0x7f, code) &&
        masked(b, 0x4a, 0x7f, 1) && masked(b, 0x4d, 0x7f, 1) &&
        healthy(b) && masked(b, 0x46, 0x80, 0x80) &&
        masked(b, 0x4e, kChannels, kChannels) && healthy(b)) return true;
    off(b);
    return false;
}
} // namespace PlrTorch
