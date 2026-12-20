// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
#include <sys/errno.h>

// Diagnostic-only observation of the Audio PD heap descriptor and the passive
// GLINK channel. Never map/dereference the advertised PA or issue an RPC.
namespace plraudio {
enum Heap : unsigned {
    NoMap, NoProperty, BadEncoding, ZeroAddress, BadSize, Unaligned, NotDma32, Valid
};
enum Rpc : unsigned {
    NotRequested, Ineligible, NoSlot, Broken, Timeout, Up, ApmFailed, Pending
};
struct Diagnostic {
    Heap heap = NoMap;
    Rpc rpc = NotRequested;
    unsigned dxeWindow = 0, pool4m = 0, waitMs = 0, polls = 0;
    int apm = 0;

    void inspect(bool map, bool property, const void *data, unsigned bytes)
    {
        dxeWindow = pool4m = 0;
        if (!map) { heap = NoMap; return; }
        if (!property) { heap = NoProperty; return; }
        if (!data || bytes != 16) { heap = BadEncoding; return; }
        uint64_t pair[2];
        __builtin_memcpy(pair, data, sizeof(pair));
        constexpr uint64_t heapSize = 3ULL << 20;
        if (!pair[0]) heap = ZeroAddress;
        else if (pair[1] != heapSize) heap = BadSize;
        else if (pair[0] & 4095) heap = Unaligned;
        else if (pair[0] > (1ULL << 32) - heapSize) heap = NotDma32;
        else {
            // The stock pool has 4 MiB alignment. A suballocation need not.
            heap = Valid;
            dxeWindow = pair[0] >= 0xbbd40000ULL && pair[0] <= 0xc2240000ULL - heapSize;
            pool4m = (pair[0] & ((4ULL << 20) - 1)) == 0;
        }
    }

    void prepare(int status, bool requested, bool eligible, bool slot)
    {
        apm = status;
        polls = waitMs = 0;
        rpc = apm ? ApmFailed : !requested ? NotRequested : !eligible ? Ineligible :
              !slot ? NoSlot : Pending;
    }

    // The existing ADSP worker is the only GLINK owner. Preserve its 5 ms
    // sleep cadence. Bound both clock time and iterations on a stalled clock.
    template <class Clock, class Poll, class Sleep>
    void wait(Clock clockMs, Poll poll, Sleep sleep)
    {
        if (rpc != Pending) return;
        const uint64_t start = clockMs();
        for (;;) {
            const uint64_t before = clockMs() - start;
            if (before > 3000) {
                waitMs = before > UINT32_MAX ? UINT32_MAX : static_cast<unsigned>(before);
                rpc = Timeout;
                return;
            }
            ++polls;
            rpc = poll();
            const uint64_t elapsed = clockMs() - start;
            waitMs = elapsed > UINT32_MAX ? UINT32_MAX : static_cast<unsigned>(elapsed);
            if (rpc == Broken) return;
            if (elapsed > 3000) { rpc = Timeout; return; }
            if (rpc != Pending) return;
            if (elapsed >= 3000 || polls >= 601 || (!elapsed && polls == 600)) { rpc = Timeout; return; }
            sleep();
        }
    }

    int result() const
    {
        if (apm) return apm;
        switch (rpc) {
        case NoSlot: return ENOSPC;
        case Broken: return EPIPE;
        case Timeout: return ETIMEDOUT;
        case Pending: return EINPROGRESS;
        case Up: break;
        default: return ENOTSUP;
        }
        if (heap == NoMap || heap == NoProperty) return ENOENT;
        if (heap == NotDma32) return ERANGE;
        if (heap != Valid) return EINVAL;
        // Valid shape and transport do not prove an exclusive lease or a
        // functioning audio domain. No path proceeds to attach or playback.
        return ENOTSUP;
    }
};
}
