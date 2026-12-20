// SPDX-License-Identifier: BSD-2-Clause-Patent
// One externally authorized, one-shot UIM read on the PMIC serial consumer.
// No platform code issues a handoff by default. Never allocate on a kernel stack.
#pragma once
#include "PlrMpssOwner.hpp"
#include "Sm8750Scm.h"

namespace plrmpss {
class UimWorker final {
public:
    // A receipt is produced by a trusted external PAS caller, never by this class.
    struct Receipt {
        uint64_t ticket, ms;
        unsigned generation;
        Sm8750SmcResult result;
    };
    struct Handoff {
        uint64_t ticket, expiresMs;
        unsigned generation, restart;
        uint32_t localNode, peerNode, discoveryMs, queryMs;
        // Exact offsets in the pinned, coherent C11 window. The AP has exclusive
        // ownership of TX head/data and RX tail. The peer owns the other indices.
        volatile uint8_t *base;
        size_t bytes;
        uint32_t partition, inbound, descriptor, tx, rx;
        bool exclusive, drained, coherent, routeVerified;
        Receipt dtb, modem;
    };
    struct Result {
        uint64_t ticket, startedMs, completedMs;
        unsigned generation;
        Cards cards;
        Slots slots;
        uint8_t mappedReady;
    };
    enum class Phase : unsigned {
        Idle, Posted, Discovering, Querying, Watching,
        Rejected, ClockLost, LeaseLost, StateLost, LinkLost, RouteLost,
        DiscoveryTimeout, QueryTimeout, QueryFailed, Cancelled, ConsumerGone
    };
    // Called only on the PMIC consumer. Must not block, call back into the
    // owner, unmap or free storage. current() verifies the entire grant and
    // its provenance independently before any access through base.
    struct Hooks {
        void *context;
        bool (*current)(void *, const Handoff &);
        void (*kick)(void *);
        void (*answer)(void *, const Result &);
    };
    UimWorker(const Handoff &h, Hooks hooks) : grant(h), ops(hooks) {}
    UimWorker(const UimWorker &) = delete;
    UimWorker &operator=(const UimWorker &) = delete;

    // A nonzero cookie only identifies the observed generation. It does not
    // certify ownership, authentication, readiness, or any particular route.
    static unsigned availableGeneration();
    bool post();
    Phase phase() const { return Phase(__atomic_load_n(&status, __ATOMIC_ACQUIRE)); }
    void cancel() { __atomic_store_n(&cancelled, true, __ATOMIC_RELEASE); }
    // After successful post, keep *all* storage pinned until released().
    bool released() const { return phase() >= Phase::Rejected; }

private:
    friend class MpssSerial;
    const Handoff grant;
    const Hooks ops;
    Owner owner{};
    Qmux mux{};
    PlrMpssGlink glink{};
    unsigned status{}, route{}, sample{}, sentHead{}, consumedTail{};
    uint64_t lastMs{}, began{}, requested{};
    uint8_t cid{};
    bool cancelled{}, claimed{};
    bool stopping() const { return __atomic_load_n(&cancelled, __ATOMIC_ACQUIRE); }
    void publish(Phase p) { __atomic_store_n(&status, unsigned(p), __ATOMIC_RELEASE); }
    bool contract(uint64_t now) const;
    bool layout() const;
    bool indices(bool initial, bool after);
    bool attach(uint64_t now);
    bool queue(uint64_t now);
    Phase guard(uint64_t &now, bool first, bool after=false);
    Phase step();
    void close();
};
} // namespace plrmpss

// Called by the generated PMIC thread. Entry alone cannot post work.
extern "C" bool plr61_mpss_enter();
extern "C" bool plr61_mpss_pump();
extern "C" bool plr61_mpss_leave();
