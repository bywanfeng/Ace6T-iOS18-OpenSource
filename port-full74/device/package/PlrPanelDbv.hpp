// SPDX-License-Identifier: BSD-2-Clause-Patent
// AA607 DSI v2.10 command format from Ace6t PeripheralIO.h and NativeLegacyDisplay.cpp.
// The firmware owns scanout. Do not force the link on or reset its FIFO.
#pragma once
#include <stdint.h>

namespace plrpanel {
constexpr uint32_t MaxDbv = 3515;
enum Result { Done, Busy, NoLink, TimedOut, InFlight };

template<class Window, class Delay>
Result brightness(Window &dsi, Window &cc, uint32_t level, Delay delay) {
    if (!level || level > MaxDbv) return NoLink;
    const auto cg = cc.read(0);
    if (cg & 0x2a0u) cc.write(0, cg & ~0x2a0u);
    const auto clk = dsi.read(0x11c);
    dsi.write(0x11c, clk | 0x00200b3fu);
    auto restoreClock = [&] {
        dsi.write(0x11c, clk);
        if (cg & 0x2a0u) cc.write(0, cg);
    };
    if (!dsi.read(0) || (dsi.read(4) & 5u) != 5u) {
        restoreClock();
        return NoLink;
    }
    for (unsigned i = 0; i < 800 && (dsi.read(8) & 6u); ++i) delay(25);
    if ((dsi.read(8) & 6u) || dsi.read(0x15c)) {
        restoreClock();
        return Busy;
    }
    const auto trig = dsi.read(0x84), sched = dsi.read(0x100), window = dsi.read(0x104);
    const auto dma = dsi.read(0x3c), dma1 = dsi.read(0x390), len = dsi.read(0x4c);
    const auto enables = dsi.read(0x110) & 0xa222aa02u;
    dsi.write(0x84, (trig & ~0x000f000fu) | 4u);
    dsi.write(0x100, 0);
    dsi.write(0x104, 0);
    dsi.write(0x110, enables | 3u);
    dsi.write(0x15c, 0x30006);
    dsi.write(0x17c, 0xc0390003);
    dsi.write(0x17c, 0xff000051u | ((level >> 8) << 8) | ((level & 255u) << 16));
    dsi.write(0x3c, (dma & ~0xc4000000u) | 0x10000000u);
    dsi.write(0x390, dma1 & ~2u);
    dsi.write(0x4c, 8);
    dsi.write(0x90, 1);
    for (unsigned i = 0; i < 800 && !(dsi.read(0x110) & 1u); ++i) delay(25);
    const bool done = dsi.read(0x110) & 1u;
    // No ownership of an active command after timeout. Never issue another.
    if (!done && (dsi.read(8) & 2u)) return InFlight;
    dsi.write(0x110, enables | 1u);
    dsi.write(0x15c, 0);
    dsi.write(0x3c, dma);
    dsi.write(0x390, dma1);
    dsi.write(0x4c, len);
    dsi.write(0x104, window);
    dsi.write(0x100, sched);
    dsi.write(0x84, trig);
    restoreClock();
    return done ? Done : TimedOut;
}
}
