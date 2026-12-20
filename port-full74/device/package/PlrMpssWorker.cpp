// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrMpssWorker.hpp"
#include <kern/thread.h>

using namespace plrmpss;
extern "C" {
bool plr59_attach(Owner *, PlrMpssGlink *, uint32_t, uint32_t, uint64_t, plrrmtfs::QmiServer *, bool);
bool plr59_mpss_auth(unsigned, const Sm8750SmcResult *, uint64_t);
bool plr59_poll(Owner *, uint64_t);
void plr59_stop(Owner *);
bool plr59_qmux_bind(Owner *, Qmux *);
unsigned plr59_qmux_submit(Qmux *, unsigned, const uint8_t *, size_t, uint32_t, Qmux::Reply *);
bool plr59_qmux_take(Qmux *, unsigned, Qmux::Completion *);
}

namespace plrmpss {
namespace {
using Phase = UimWorker::Phase;
constexpr unsigned kPartition = 0x7c000, kFifo = 0x4000;
constexpr uintptr_t kIdle = 1;
static_assert(alignof(UimWorker) > kIdle);
// Closed (0), open and idle (1), or one pinned, immutable offer. The producer
// cannot touch Runtime. Only the registered thread can transition an offer.
uintptr_t mailbox;
unsigned published;
uint64_t ticketFloor;
uint16_t wireFloor;
thread_t consumer;
bool entered;
}
unsigned UimWorker::availableGeneration() {
    return __atomic_load_n(&published, __ATOMIC_ACQUIRE);
}
bool UimWorker::post() {
    unsigned idle = unsigned(Phase::Idle);
    if (!__atomic_compare_exchange_n(&status, &idle, unsigned(Phase::Posted), false,
                                     __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) return false;
    uintptr_t expected = kIdle;
    if (__atomic_compare_exchange_n(&mailbox, &expected, uintptr_t(this), false,
                                    __ATOMIC_RELEASE, __ATOMIC_RELAXED)) return true;
    publish(Phase::Idle);
    return false;
}

bool UimWorker::contract(uint64_t now) const {
    const auto &g = grant;
    const auto base = uintptr_t(g.base), self = uintptr_t(this);
    if (!ops.current || !ops.kick || !ops.answer || !ops.context ||
        !g.ticket || g.ticket <= ticketFloor || !g.generation || g.restart > 1 ||
        !g.exclusive || !g.drained || !g.coherent || !g.routeVerified ||
        !base || (base & 7) || g.bytes != smem::kBytes || base > UINTPTR_MAX - g.bytes ||
        (base < self + sizeof(*this) && self < base + g.bytes) ||
        g.partition < 4096 || (g.partition & 7) || g.partition > smem::kTable - kPartition ||
        g.localNode >= kControl || g.peerNode >= kControl || g.localNode == g.peerNode ||
        !g.discoveryMs || g.discoveryMs > 30000 || !g.queryMs || g.queryMs > 30000 ||
        g.dtb.ticket != g.ticket || g.modem.ticket != g.ticket ||
        g.dtb.generation != g.generation || g.modem.generation != g.generation ||
        !g.dtb.ms || g.dtb.ms > g.modem.ms || !Runtime::currentAt(now, g.dtb.ms) ||
        !Runtime::currentAt(now, g.modem.ms)) return false;
    return true;
}

// snapshot() also checks partition overlap, duplicates and SMP2P contents.
// Independently match the trusted offsets and extents to *this* AP/MPSS table.
// Never use FIFO pointers obtained solely from untrusted metadata.
bool UimWorker::layout() const {
    const auto &g = grant;
    const smem::ReadOnly rd{reinterpret_cast<const volatile uint32_t *>(g.base)};
    const unsigned p = g.partition;
    const auto count = rd(smem::kTable + 8);
    if (!count || count > (4096-32)/48) return false;
    unsigned pair = 0;
    for (unsigned i=0; i<count; ++i) {
        const unsigned entry = smem::kTable + 32 + i*48;
        const unsigned start = rd(entry), size = rd(entry+4), hosts = rd(entry+12);
        if (start == p) {
            if (pair || size != kPartition || (hosts != 1 && hosts != 0x10000)) return false;
            pair = hosts;
        } else if (size && start < p + kPartition && uint64_t(start) + size > p) return false;
    }
    const unsigned end = rd(p+12);
    if (!pair || rd(p) != 0x54525024 || rd(p+4) != pair || rd(p+8) != kPartition ||
        end < 32 || end > kPartition || (end & 3) || rd(p+16) != kPartition) return false;
    unsigned seen = 0, items = 0;
    smem::orderReads();
    for (unsigned off=32; off<end;) {
        if (++seen > 512 || end-off < 16) return false;
        const auto tag = rd(p+off), n = rd(p+off+4), pad = rd(p+off+8);
        const unsigned head = pad >> 16, tail = pad & 0xffff;
        if ((tag & 0xffff) != 0xa5a5 || ((n | head) & 3) || n <= tail ||
            head > end-off-16 || n > end-off-16-head) return false;
        off += 16 + head;
        const unsigned data = p+off, size = n-tail;
        unsigned bit = 0;
        switch (tag >> 16) {
        case 435: if (data != g.inbound || size != 340) return false; bit=1; break;
        case 478: if (data != g.descriptor || size != 32) return false; bit=2; break;
        case 479: if (data != g.tx || size != kFifo || (data & 7)) return false; bit=4; break;
        case 480: if (data != g.rx || size != kFifo || (data & 7)) return false; bit=8; break;
        default: break;
        }
        if (items & bit) return false;
        items |= bit;
        off += n;
    }
    smem::orderReads();
    return items == 15 && end == rd(p+12) && rd(p+16) == kPartition;
}
bool UimWorker::indices(bool initial, bool after) {
    const auto *d = reinterpret_cast<const volatile uint32_t *>(grant.base + grant.descriptor);
    const unsigned txTail = d[0], txHead = d[1], rxTail = d[2], rxHead = d[3];
    if (((txHead|txTail|rxHead|rxTail) & 7) || txHead >= kFifo || txTail >= kFifo ||
        rxHead >= kFifo || rxTail >= kFifo) return false;
    // Even aligned, in-range AP cursor movement outside this consumer is
    // incompatible with an exclusive handoff. Peer-owned indices may move.
    if (!initial && !after && (sentHead!=txHead || consumedTail!=rxTail)) return false;
    sentHead=txHead;
    consumedTail=rxTail;
    return !initial || (txHead == txTail && rxHead == rxTail);
}
Phase UimWorker::guard(uint64_t &now, bool first, bool after) {
    if (stopping()) return Phase::Cancelled;
    now = runtimeClock(nullptr);
    if (!now || (!first && !Runtime::currentAt(now, lastMs))) return Phase::ClockLost;
    if (first && (!contract(now) || runtime().needsObservation())) return Phase::Rejected;
    if (runtime().generation() != grant.generation) return Phase::StateLost;
    if (now >= grant.expiresMs || !ops.current(ops.context, grant)) return Phase::LeaseLost;
    if (stopping()) return Phase::Cancelled;
    const auto stamp = runtimeClock(nullptr);
    if (!Runtime::currentAt(stamp, now)) return Phase::ClockLost;
    if (stamp >= grant.expiresMs) return Phase::LeaseLost;
    const auto obs = smem::snapshot(grant.base, grant.bytes);
    if (obs.result != smem::Valid || (obs.state & 0x8b) != 2 || obs.restart != grant.restart ||
        !layout() || !indices(first,after)) return Phase::StateLost;
    now = runtimeClock(nullptr);
    if (!Runtime::currentAt(now, stamp) || (!first && !Runtime::currentAt(now, lastMs)))
        return Phase::ClockLost;
    if (now >= grant.expiresMs) return Phase::LeaseLost;
    if (first) {
        if (!contract(now)) return Phase::Rejected;
        ticketFloor = grant.ticket;
        claimed = true;
        if (!plr59_mpss_auth(grant.generation, &grant.dtb.result, now) ||
            !plr59_mpss_auth(grant.generation, &grant.modem.result, now)) return Phase::Rejected;
    }
    runtime().observe(obs, now);
    if (runtime().generation() != grant.generation || !runtime().ready(now)) return Phase::StateLost;
    lastMs = now;
    return Phase::Idle; // guard passed
}
bool UimWorker::attach(uint64_t now) {
    auto *d = reinterpret_cast<volatile uint32_t *>(grant.base + grant.descriptor);
    // plr_mpss_glink_init resets shared indices. Bind exclusively to the
    // drained grant and initialize *only* our disconnected local state.
    glink.tx = {d+1,d,grant.base+grant.tx,kFifo};
    glink.rx = {d+3,d+2,grant.base+grant.rx,kFifo};
    glink.kick = [](void *ctx) {
        auto &w = *static_cast<UimWorker *>(ctx);
        // GLINK has committed its own cursor changes. A doorbell may let
        // the peer advance TX tail and RX head, never our two indices.
        const auto head = *w.glink.tx.head, tail = *w.glink.rx.tail;
        w.ops.kick(w.ops.context);
        // Do not start a second send in the same bounded Owner pass if
        // notification revealed a reset, elapsed lease, or cancellation.
        const auto stamp = runtimeClock(nullptr);
        if (w.stopping() || !Runtime::currentAt(stamp, w.lastMs) ||
            stamp >= w.grant.expiresMs || !w.ops.current(w.ops.context, w.grant)) {
            w.glink.broken = 1;
            return;
        }
        const auto obs = smem::snapshot(w.grant.base, w.grant.bytes);
        if (obs.result != smem::Valid || (obs.state & 0x8b) != 2 ||
            obs.restart != w.grant.restart || !w.layout() ||
            *w.glink.tx.head != head || *w.glink.rx.tail != tail) w.glink.broken = 1;
    };
    glink.kick_context = this;
    glink.features = PLR_MPSS_GLINK_FEATURE_INTENT_REUSE;
    glink.next_lcid = 1;
    began = now;
    if (wireFloor > 0xfffd || !owner.inheritTransactions(wireFloor)) return false;
    return plr59_attach(&owner, &glink, grant.localNode, grant.peerNode, now, nullptr, grant.exclusive);
}
bool UimWorker::queue(uint64_t now) {
    using D = Qmux::Disposition;
    if (!plr59_qmux_bind(&owner, &mux)) return false;
    constexpr uint8_t ctl[] = {1,15,0,0,0,0,0,1,0x22,0,4,0,1,1,0,11};
    Qmux::Reply reply{};
    if (plr59_qmux_submit(&mux,0,ctl,sizeof ctl,grant.queryMs,&reply) != unsigned(D::Control) ||
        reply.length != 24 || reply.bytes[7] != 1 || reply.bytes[8] != 0x22 ||
        detail::u32(reply.bytes+15) || reply.bytes[22] != 11 || !reply.bytes[23]) return false;
    cid = reply.bytes[23];
    // Only Get Card Status and Get Slot Status. No arbitrary host ingress.
    for (unsigned i=0; i<2; ++i) {
        const uint8_t req[] = {1,12,0,0,11,cid,0,uint8_t(41+i),0,uint8_t(QueryState::message(i)),0,0,0};
        if (plr59_qmux_submit(&mux,0,req,sizeof req,grant.queryMs,&reply) != unsigned(D::Queued))
            return false;
    }
    // Reserve both IDs before any later poll can put them on the wire.
    wireFloor = owner.observations().highWater;
    const auto &u = owner.observations().uim;
    route = u.generation;
    sample = owner.pinUimSample();
    requested = now;
    return sample != 0;
}
Phase UimWorker::step() {
    const bool first = phase() == Phase::Posted;
    uint64_t now;
    auto verdict = guard(now, first);
    if (verdict != Phase::Idle) return verdict;
    if (first) {
        if (!attach(now)) return Phase::LinkLost;
        publish(Phase::Discovering);
    }
    if (phase()==Phase::Discovering && now-began >= grant.discoveryMs) return Phase::DiscoveryTimeout;
    if (phase()==Phase::Querying && now-requested >= grant.queryMs) return Phase::QueryTimeout;
    if (!plr59_poll(&owner,now)) return Phase::LinkLost;
    // Includes the case where a kick delivered a concurrent revocation or SSR.
    verdict = guard(now, false, true);
    if (verdict != Phase::Idle) return verdict;
    const auto &state = owner.observations();
    const auto &u = state.uim;
    if (phase()==Phase::Discovering) {
        if (now-began >= grant.discoveryMs) return Phase::DiscoveryTimeout;
        if (!state.open || !u.hello || !u.uim.port) return Phase::Discovering;
        return queue(now) ? Phase::Querying : Phase::QueryFailed;
    }
    if (route != u.generation || sample != u.sample || !state.open) return Phase::RouteLost;
    if (phase()==Phase::Watching) return Phase::Watching;
    if (now-requested >= grant.queryMs) return Phase::QueryTimeout;
    for (unsigned i=0; i<2; ++i) {
        const auto outcome = state.jobs[i].state;
        if (outcome == Outcome::Timeout) return Phase::QueryTimeout;
        if (outcome != Outcome::Answer && outcome != Outcome::Waiting && outcome != Outcome::Queued)
            return Phase::QueryFailed;
    }
    if (state.jobs[0].state != Outcome::Answer || state.jobs[1].state != Outcome::Answer)
        return Phase::Querying;
    Result result{grant.ticket,requested,now,grant.generation,{},{},0};
    for (unsigned i=0; i<2; ++i) {
        Qmux::Completion done{};
        if (!plr59_qmux_take(&mux,i,&done) || done.outcome != Outcome::Answer ||
            done.transaction != 41+i || done.channel || done.service != 11 ||
            done.cid != cid || done.kind != Query(i)) return Phase::QueryFailed;
        if (!i) result.cards = done.cards;
        else result.slots = done.slots;
    }
    if (!result.cards.count || !result.slots.count || detail::conflict(result.cards,result.slots))
        return Phase::QueryFailed;
    result.mappedReady = u.mappedReady();
    verdict = guard(now, false);
    if (verdict != Phase::Idle) return verdict;
    if (now-requested >= grant.queryMs) return Phase::QueryTimeout;
    result.completedMs = now;
    if (stopping()) return Phase::Cancelled;
    ops.answer(ops.context,result);
    return Phase::Watching;
}
void UimWorker::close() {
    mux.detach();
    plr59_stop(&owner);
    if (claimed && runtime().generation()==grant.generation) runtime().reset();
    glink.kick = nullptr;
    glink.kick_context = nullptr;
    glink.tx = {};
    glink.rx = {};
}

class MpssSerial {
public:
    static bool enter() {
        thread_t empty = nullptr;
        const auto who = current_thread();
        if (!who || !__atomic_compare_exchange_n(&consumer, &empty, who, false,
                                                 __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) return false;
        __atomic_store_n(&mailbox, kIdle, __ATOMIC_RELEASE);
        return true;
    }
    static bool pump(bool leave) {
        // Foreign callers cannot race a legitimate leave() by taking a
        // shared try-lock. Only the registered thread touches entered.
        const auto who = current_thread();
        if (!who || who != __atomic_load_n(&consumer, __ATOMIC_ACQUIRE) || entered) return false;
        entered = true;
        const auto slot = leave ? __atomic_exchange_n(&mailbox, uintptr_t(0), __ATOMIC_ACQ_REL)
                                : __atomic_load_n(&mailbox, __ATOMIC_ACQUIRE);
        if (slot > kIdle) {
            auto &worker = *reinterpret_cast<UimWorker *>(slot);
            const auto next = leave ? Phase::ConsumerGone : worker.step();
            if (next >= Phase::Rejected) {
                worker.close();
                if (!leave) __atomic_store_n(&mailbox, kIdle, __ATOMIC_RELEASE);
            }
            worker.publish(next); // last access before a producer may free it
        }
        const unsigned gen = leave ? 0 : runtime().generation();
        if (gen != __atomic_load_n(&published, __ATOMIC_RELAXED))
            __atomic_store_n(&published, gen, __ATOMIC_RELEASE);
        entered = false;
        if (leave) __atomic_store_n(&consumer, static_cast<thread_t>(nullptr), __ATOMIC_RELEASE);
        return true;
    }
};
} // namespace plrmpss

extern "C" bool plr61_mpss_enter() { return MpssSerial::enter(); }
extern "C" bool plr61_mpss_pump() { return MpssSerial::pump(false); }
extern "C" bool plr61_mpss_leave() { return MpssSerial::pump(true); }
