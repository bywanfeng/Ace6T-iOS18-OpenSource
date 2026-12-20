// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace plrdisplay {
// 1..3 describe successful A829 paths. 4..9 mean the renderer tried the
// CPU fallback. The final IOReturn is reported independently of that cause.
enum class PresentPath : unsigned {
    Rejected, Texture, Image, Staged, NotReady, BadSurface, Import, Packet, Submit, Mismatch
};

// One stack-only record per lease. Values are mach_absolute_time intervals
// except storeEnd, which marks the end of the CPU's output pass.
struct PresentTiming {
    PresentPath path = PresentPath::Rejected;
    bool checked = false, combine = false, burst = false;
    uint64_t import = 0, build = 0, submit = 0, release = 0, check = 0;
    uint64_t store = 0, storeEnd = 0;
};

constexpr unsigned presentUs(uint64_t ns) {
    return ns / 1000 > UINT32_MAX ? UINT32_MAX : unsigned(ns / 1000);
}
// 22G100's serial console stores 255 bytes including the newline. Eight
// bounded stage fields leave room for full uint32 gap and total durations.
constexpr unsigned presentStageUs(unsigned us) {
    return us > 99999999u ? 99999999u : us;
}
constexpr bool presentPeriodic(unsigned frame) {
    return frame && (frame == 1 || frame == 16 || frame == 64 || frame == 128 ||
                     frame == 512 || !(frame & 2047u));
}
constexpr bool presentRare(unsigned n) {
    return n && !(n & (n - 1u));
}
// A long interval may simply be a static scene. Keep it separate from a
// slow copy, a failed return, or a CPU fallback. Never emit per-frame logs.
struct PresentSampler {
    unsigned counts[13]{};
    bool extra(PresentPath path, unsigned result, unsigned totalUs, unsigned gapUs) {
        unsigned bucket;
        if (result || unsigned(path) > unsigned(PresentPath::Mismatch)) bucket = 10;
        else if (unsigned(path) >= unsigned(PresentPath::Staged)) bucket = unsigned(path);
        else if (totalUs >= 16667) bucket = 11;
        else if (gapUs >= 50000) bucket = 12;
        else return false;
        return presentRare(++counts[bucket]);
    }
};
} // namespace plrdisplay
