// SPDX-License-Identifier: BSD-2-Clause-Patent
// A single PMIC worker owns this clock. No timer, transport, or MMIO here.
#pragma once
#include "PlrMpssSnapshot.hpp"

namespace plrmpss {
class MpssSchedule {
    // The first ten records retain R59's cadence and wire format. Later
    // deadlines are relative to the first sample, never to boot wall time.
    static constexpr unsigned checkpoints[] = {
        90, 120, 180, 300, 900, 1800, 3600, 5400, 7200, 14400, 21600, 28800
    };
    static constexpr unsigned period = 4 * 3600, horizon = 7 * 86400;
    static constexpr unsigned regularCount =
        10 + sizeof(checkpoints) / sizeof(*checkpoints) + (horizon - 28800) / period;
    static_assert(regularCount == 62);
    static constexpr unsigned extraLimit = 99 - regularCount;

    uint64_t nextMs = 0;
    unsigned nextRegular = checkpoints[0], reports = 0, extras = 0;
    smem::Observation last{};
    bool haveLast = false;

    static unsigned following(unsigned now) {
        for (unsigned second : checkpoints)
            if (second > now) return second;
        return (now / period + 1) * period;
    }
public:
    struct Decision {
        unsigned waitMs; // Zero permanently disarms the observer.
        unsigned sample, elapsed, changed;
        bool emit;
    };
    Decision record(uint64_t ms, const smem::Observation &o) {
        if (ms / 1000 > horizon || reports >= 99 || nextRegular > horizon) return {};
        if (ms < nextMs) return {unsigned(nextMs - ms), 0, 0, 0, false};
        const unsigned seconds = unsigned(ms / 1000);
        const bool early = reports < 10;
        const bool regular = early || seconds >= nextRegular;
        // A torn snapshot is not evidence of a transition. Preserve each
        // scheduled checkpoint even under continuous changes or a long stall.
        const bool changed = !regular && haveLast && extras < extraLimit && o.result != smem::Changed &&
            (last.result != o.result || last.items != o.items ||
             last.state != o.state || last.restart != o.restart);
        const bool emit = regular || changed;
        const unsigned sample = reports;
        if (emit) {
            ++reports;
            if (changed) ++extras;
        }
        if (o.result != smem::Changed) { last = o; haveLast = true; }
        if (reports < 10) {
            nextMs = ms + (reports < 5 ? 1000 : 10000);
        } else {
            // Skip missed checkpoints instead of manufacturing catch-up logs.
            nextRegular = following(seconds);
            nextMs = uint64_t(nextRegular) * 1000;
            if (extras < extraLimit && seconds >= checkpoints[0]) {
                const uint64_t probe = ms + (seconds < 1800 ? 30000 :
                                              seconds < 28800 ? 120000 : 900000);
                if (probe < nextMs) nextMs = probe;
            }
        }
        const unsigned wait = seconds == horizon || reports >= 99 ? 0 : unsigned(nextMs - ms);
        return {wait, sample, seconds, unsigned(changed), emit};
    }
};
} // namespace plrmpss
