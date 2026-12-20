// SPDX-License-Identifier: BSD-2-Clause-Patent
// Schedules are tested with elapsed time, never a device or wall clock.
#include "PlrMpssSchedule.hpp"
#include <cassert>
#include <cstdio>
#include <vector>

using namespace plrmpss;
static constexpr smem::Observation absent{smem::NoInbound, 12, 0, 0};
static constexpr smem::Observation present{smem::Valid, 31, 2, 0};
static constexpr smem::Observation torn{smem::Changed, 0, 0, 0};
static std::vector<unsigned> expected() {
    std::vector<unsigned> at = {0,1,2,3,4,14,24,34,44,54,90,120,180,300,900,1800,
                                3600,5400,7200,14400,21600,28800};
    for (unsigned hours = 12; hours <= 168; hours += 4) at.push_back(hours * 3600);
    return at;
}

static void fullRun(bool flap, bool late) {
    MpssSchedule schedule{};
    std::vector<unsigned> fixed;
    unsigned rows = 0, extra = 0, polls = 0;
    uint64_t ms = 0;
    for (;;) {
        const auto d = schedule.record(ms, flap && (polls & 1) ? present : absent);
        assert(++polls < 1200);
        if (d.emit) {
            assert(d.sample == rows++ && d.sample <= 98 && d.elapsed == ms / 1000);
            if (d.changed) {
                assert(flap && d.sample >= 10 && d.elapsed > 90);
                ++extra;
            } else fixed.push_back(d.elapsed);
        }
        if (!d.waitMs) break;
        assert(d.waitMs <= 14400000);
        ms += d.waitMs;
        // A PMIC wakeup may be a little late. Fixed late checkpoints stay
        // anchored even if a low-frequency poll drifts.
        if (late) ms += 80;
    }
    assert(fixed == expected());
    assert(extra == (flap ? 37u : 0u) && rows == 62 + extra);
    assert(!schedule.record(ms, absent).waitMs);
}

int main() {
    for (bool flap : {false, true}) for (bool late : {false, true}) fullRun(flap, late);
    MpssSchedule s{};
    for (unsigned t : expected()) {
        if (t > 120) break;
        assert(s.record(t * 1000u, absent).emit);
    }
    assert(!s.record(149999, present).emit);
    assert(!s.record(150000, torn).emit);
    assert(s.record(180000, torn).emit);
    assert(!s.record(210000, absent).emit);
    const auto change = s.record(240000, present);
    assert(change.emit && change.changed && change.sample == 13);
    assert(!s.record(240000, absent).emit && !s.record(220000, absent).emit);
    const auto restart = s.record(270000, {smem::Valid, 31, 2, 1});
    assert(restart.emit && restart.changed && restart.waitMs == 30000);
    const auto skip = s.record(21635009, absent);
    assert(skip.emit && !skip.changed && skip.elapsed == 21635 && skip.waitMs == 120000);
    assert(!s.record(21635009, present).emit);
    assert(!s.record(UINT64_MAX, present).emit);
    const auto final = s.record(604800321, absent);
    assert(final.emit && !final.waitMs && !final.changed);
    assert(!s.record(604800322, present).emit);
    std::puts("PASS MPSS 62 fixed + at most 37 changes, 7 days, jitter, missed polls and torn metadata");
}
