// SPDX-License-Identifier: BSD-2-Clause-Patent
// Compacted 10-slot HID multitouch report matching TouchDescriptor.inc (Report ID 3).
// Unlike sparse slot-indexed layouts, active and lifting fingers are packed from
// entry 0 so bytes[61] (Contact Count) always matches the leading valid entries.
#pragma once

#include <stdint.h>
#include <string.h>

struct PlrHidTouchReport {
    static constexpr unsigned Slots = 10;
    static constexpr unsigned SlotBytes = 6;
    uint8_t bytes[1 + Slots * SlotBytes + 1] = {3};
    uint16_t held = 0;
    uint16_t prevHeld = 0;
    uint16_t x[Slots]{};
    uint16_t y[Slots]{};
    uint16_t prevX[Slots]{};
    uint16_t prevY[Slots]{};
    unsigned downCount = 0;
    unsigned releaseCount = 0;

    explicit PlrHidTouchReport(const PlrHidTouchReport *previous = nullptr) {
        if (previous) {
            prevHeld = previous->held;
            memcpy(prevX, previous->x, sizeof(prevX));
            memcpy(prevY, previous->y, sizeof(prevY));
        }
    }

    void put(unsigned slot, uint16_t px, uint16_t py) {
        if (slot >= Slots || (held & (1u << slot))) return;
        x[slot] = px;
        y[slot] = py;
        held |= uint16_t(1u << slot);
        ++downCount;
    }

    bool finish() {
        memset(bytes + 1, 0, Slots * SlotBytes);
        unsigned out = 0;
        releaseCount = 0;
        for (unsigned slot = 0; slot < Slots && out < Slots; ++slot) {
            if (!(held & (1u << slot))) continue;
            uint8_t *f = bytes + 1 + out * SlotBytes;
            f[0] = 3; // Valid finger with tip down.
            f[1] = static_cast<uint8_t>(slot + 1);
            f[2] = static_cast<uint8_t>(x[slot]);
            f[3] = static_cast<uint8_t>(x[slot] >> 8);
            f[4] = static_cast<uint8_t>(y[slot]);
            f[5] = static_cast<uint8_t>(y[slot] >> 8);
            ++out;
        }
        for (unsigned slot = 0; slot < Slots && out < Slots; ++slot) {
            if (!(prevHeld & (1u << slot)) || (held & (1u << slot))) continue;
            uint8_t *f = bytes + 1 + out * SlotBytes;
            f[0] = 2; // Valid finger with tip up at last known coordinates.
            f[1] = static_cast<uint8_t>(slot + 1);
            f[2] = static_cast<uint8_t>(prevX[slot]);
            f[3] = static_cast<uint8_t>(prevX[slot] >> 8);
            f[4] = static_cast<uint8_t>(prevY[slot]);
            f[5] = static_cast<uint8_t>(prevY[slot] >> 8);
            ++out;
            ++releaseCount;
        }
        bytes[sizeof(bytes) - 1] = static_cast<uint8_t>(out);
        return out != 0;
    }
};
