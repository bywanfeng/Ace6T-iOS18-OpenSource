// SPDX-License-Identifier: BSD-2-Clause-Patent
// Passive, single-owner parser for one direct MPSS IPCRTR link. The transport
// retains every buffer. There is no I/O, scheduling, allocation or logging here.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace plrmpss {

constexpr size_t kMaxPayload = 4096;
constexpr size_t kMaxFrame = 32 + kMaxPayload;
constexpr uint16_t kCardStatus = 0x002f, kSlotStatus = 0x0047;
constexpr uint32_t kControl = 0xfffffffeu, kBroadcast = 0xffffffffu;
constexpr unsigned kMaxSlots = 8, kMaxApps = 8, kMaxServers = 4;
enum class Event : uint8_t {
    Ignored, Invalid, Hello, Bye, Server, Removed, Cards, Slots, Failure, Timeout, Stale, Conflict
};

struct Endpoint { uint32_t node, port, instance; };
// Each mask uses bit i for entry i. A zero count means no validated sample.
// Logical UIM status and physical tray presence are independent observations.
struct Cards {
    uint8_t count, present, absent, error, apps, pin, blocked, ready, other;
};
struct Slots {
    uint8_t count, present, absent, unknown, active;
    uint8_t logical[kMaxSlots];  // one-based when active and known, zero otherwise
};
struct Pending { uint64_t started; uint32_t waitMs, generation, sample; uint16_t tx; };
struct State {
    uint64_t clockMs;
    uint32_t localNode, localPort, peer, generation;
    uint32_t session, sample; // QRTR link lifetime and UIM observation barrier
    bool hello;
    Endpoint uim;                 // port == 0 until HELLO and a direct UIM announcement
    Endpoint servers[kMaxServers]; // only UIM instances consume slots
    Pending requests[2];
    uint16_t lastTransaction;
    Cards cards;
    Slots slots;
    // Physical tray bits with an explicit active mapping to a ready logical
    // application. A ready application alone does not identify a tray.
    uint8_t mappedReady() const {
        uint8_t mask=0;
        for (unsigned i=0;i<kMaxSlots;++i) {
            const auto logical=slots.logical[i];
            const auto bit=uint8_t(1u<<i);
            if ((slots.active & slots.present & bit) && logical && logical<=kMaxSlots &&
                logical<=cards.count && ((cards.present & cards.ready) & (1u<<(logical-1))))
                mask|=bit;
        }
        return mask;
    }
};
static_assert(sizeof(State) <= 192, "MPSS status must remain small");

namespace detail {
inline uint16_t u16(const uint8_t *p) {
    return uint16_t(p[0]) | uint16_t(uint16_t(p[1]) << 8);
}
inline uint32_t u32(const uint8_t *p) {
    return uint32_t(u16(p)) | (uint32_t(u16(p + 2)) << 16);
}
inline bool portOK(uint32_t p) { return p && p < kControl; }
inline bool same(Endpoint a, Endpoint b) {
    return a.node == b.node && a.port == b.port && a.instance == b.instance;
}
inline uint32_t next(uint32_t g) { return g == 0xffffffffu ? 1u : g + 1u; }

inline void newSample(State &s) {
    s.sample = next(s.sample);
    s.requests[0] = {};
    s.requests[1] = {};
    s.cards = {};
    s.slots = {};
}
inline void bind(State &s, Endpoint e) {
    s.generation = next(s.generation);
    s.uim = e;
    newSample(s);
}
inline void disconnect(State &s) {
    s.session = next(s.session);
    bind(s, {});
    s.hello = false;
    s.peer = 0;
    for (auto &e : s.servers) e = {};
}
inline Event choose(State &s) {
    if (!s.hello) return Event::Ignored;
    Endpoint chosen{};
    for (const auto &e : s.servers) {
        // QRTR uses the high bits for the service instance and low byte for version.
        if (e.port && (!chosen.port || (e.instance >> 8) < (chosen.instance >> 8) ||
            ((e.instance >> 8) == (chosen.instance >> 8) && e.instance > chosen.instance)))
            chosen = e;
    }
    if (same(s.uim, chosen)) return Event::Ignored;
    bind(s, chosen);
    return chosen.port ? Event::Server : Event::Removed;
}
inline Event server(State &s, const uint8_t *p, uint32_t from, bool add) {
    const uint32_t service = u32(p + 4);
    const Endpoint ep{u32(p + 12), u32(p + 16), u32(p + 8)};
    if (!(service | ep.node | ep.port | ep.instance)) return Event::Ignored; // end of list
    if (!service || ep.node != from || !portOK(ep.port)) return Event::Invalid;
    if (s.hello && s.peer != from) return Event::Stale;
    Endpoint *freeEntry = nullptr;
    for (auto &e : s.servers) {
        if (e.node == from && e.port == ep.port) {
            if (!add && (service != 0x0b || e.instance != ep.instance)) return Event::Ignored;
            if (!add || service != 0x0b) {
                e = {};  // deletion or reassignment of the port to another service
                return choose(s);
            }
            freeEntry = &e;
        }
    }
    if (!add || service != 0x0b) return Event::Ignored;
    for (auto &e : s.servers) {
        if (e.node == from && e.port && e.instance == ep.instance) {
            if (!freeEntry) freeEntry = &e;
            else if (&e != freeEntry) e = {};
        }
    }
    if (!freeEntry) for (auto &e : s.servers) if (!e.port) { freeEntry = &e; break; }
    if (!freeEntry) return Event::Invalid; // no silent replacement on capacity exhaustion
    *freeEntry = ep;
    return choose(s);
}

struct Cursor {
    const uint8_t *p;
    size_t remaining;
    const uint8_t *take(size_t n) {
        if (n > remaining) return nullptr;
        const auto *v = p;
        p += n;
        remaining -= n;
        return v;
    }
};

// libqmi UIM 0x002f / 0x0032 TLV 0x10. Skip provisioning indexes, AIDs and
// retry counters. Only SIM / USIM applications contribute to GW readiness.
inline bool readCards(Cursor c, Cards &out) {
    const auto *prefix = c.take(9);
    if (!prefix || !prefix[8] || prefix[8] > kMaxSlots) return false;
    out.count = prefix[8];
    for (unsigned i = 0; i < out.count; ++i) {
        const auto *card = c.take(6);
        if (!card || card[0] > 2 || card[1] > 5 || card[5] > kMaxApps) return false;
        const uint8_t bit = uint8_t(1u << i);
        if (card[0] != 1) {
            if (card[5]) return false; // contradictory status
            if (!card[0]) out.absent |= bit;
            else out.error |= bit;
            continue;
        }
        out.present |= bit;
        if (card[5]) out.apps |= bit;
        for (unsigned j = 0; j < card[5]; ++j) {
            const auto *app = c.take(7);
            if (!app || app[0] > 5 || app[1] > 7 || app[6] > 32 || !c.take(app[6])) return false;
            const auto *pins = c.take(7);
            if (!pins || pins[0] > 1 || pins[1] > 5 || pins[4] > 5) return false;
            if (app[0] != 1 && app[0] != 2) { out.other |= bit; continue; }
            const uint8_t pin = pins[0] ? card[1] : pins[1];
            if (app[1] == 3 || app[1] == 5 || pin >= 4) out.blocked |= bit;
            else if (app[1] == 2 || pin == 1) out.pin |= bit;
            else if (app[1] == 7) out.ready |= bit;
        }
    }
    return c.remaining == 0;
}

// UIM 0x0047 / 0x0048 TLV 0x10. Physical card state 0 is unknown, 1 absent,
// 2 present. The counted ICCID bytes are never read, copied or retained.
inline bool readSlots(Cursor c, Slots &out) {
    const auto *count = c.take(1);
    if (!count || !*count || *count > kMaxSlots) return false;
    out.count = *count;
    uint8_t mappings = 0;
    for (unsigned i = 0; i < out.count; ++i) {
        const auto *slot = c.take(10);
        if (!slot || !c.take(slot[9])) return false;
        const uint32_t physical = u32(slot), active = u32(slot + 4);
        if (physical > 2 || active > 1) return false;
        const uint8_t bit = uint8_t(1u << i);
        if (physical == 2) out.present |= bit;
        else if (physical == 1) out.absent |= bit;
        else out.unknown |= bit;
        if (active) {
            out.active |= bit;
            const uint8_t logical = slot[8];
            if (logical && logical != 0xff) {
                if (logical > kMaxSlots) return false;
                const uint8_t used = uint8_t(1u << (logical - 1));
                if (mappings & used) return false;
                mappings |= used;
                out.logical[i] = logical;
            }
        }
    }
    return c.remaining == 0;
}

// Only compare explicit active mappings, except when every physical tray
// is absent. An unknown or inactive mapping cannot prove a particular tray.
inline bool conflict(const Cards &cards, const Slots &slots) {
    if (!cards.count || !slots.count) return false;
    if (cards.present && !slots.present && !slots.unknown) return true;
    for (unsigned i=0;i<kMaxSlots;++i) {
        const auto physical=uint8_t(1u<<i);
        const auto logical=slots.logical[i];
        if (!(slots.active & physical) || !logical || logical>cards.count || logical>kMaxSlots)
            continue;
        const auto bit=uint8_t(1u<<(logical-1));
        if (((slots.absent & physical) && (cards.present & bit)) ||
            ((slots.present & physical) && (cards.absent & bit))) return true;
    }
    return false;
}
inline Event qmi(State &s, const uint8_t *p, size_t size) {
    if (size < 7 || u16(p + 5) != size - 7) return Event::Invalid;
    const uint16_t tx = u16(p + 1), msg = u16(p + 3);
    const bool response = p[0] == 2;
    if (response ? (msg != kCardStatus && msg != kSlotStatus) :
        (p[0] != 4 || (msg != 0x0032 && msg != 0x0048))) return Event::Ignored;
    const bool card = msg == kCardStatus || msg == 0x0032;
    Pending &request = s.requests[card ? 0 : 1];
    if (response && (!tx || tx != request.tx || request.generation != s.generation ||
                     request.sample != s.sample))
        return Event::Stale;
    if (response && s.clockMs - request.started >= request.waitMs) {
        request = {};
        return Event::Timeout;
    }
    Cursor c{p + 7, size - 7}, status{};
    bool result = false, failed = false;
    while (c.remaining) {
        const auto *tag = c.take(3);
        if (!tag) return Event::Invalid;
        const size_t n = u16(tag + 1);
        const auto *value = c.take(n);
        if (!value) return Event::Invalid;
        if (*tag == 2) {
            if (!response || result || n != 4) return Event::Invalid;
            const uint16_t code = u16(value), error = u16(value + 2);
            if (code > 1 || (code == 0) != (error == 0)) return Event::Invalid;
            result = true;
            failed = code != 0;
        } else if (*tag == 0x10) {
            if (status.p) return Event::Invalid;
            status = {value, n};
        }
    }
    if (response && !result) return Event::Invalid;
    Cards cards{};
    Slots slots{};
    if (status.p && !(card ? readCards(status,cards) : readSlots(status,slots)))
        return Event::Invalid;
    if (failed) {
        request = {};
        return Event::Failure;
    }
    if (!status.p) return Event::Invalid;
    // Validate the complete indication before invalidating either request.
    // A hotplug can change the physical-to-logical mapping in both directions.
    // Conflicting replies cannot establish which observation is still fresh.
    if (!response) newSample(s);
    else if (card ? conflict(cards,s.slots) : conflict(s.cards,slots)) {
        newSample(s);
        return Event::Conflict;
    }
    if (card) s.cards = cards;
    else s.slots = slots;
    request = {};
    return card ? Event::Cards : Event::Slots;
}
} // namespace detail

// Call with zero-initialized storage before first use. Owner calls reset on
// every link loss / SSR even when no BYE arrived. Same client port keeps its
// transaction high-water mark because the wire does not carry our generation.
inline void reset(State &s, uint32_t localNode, uint32_t localPort) {
    if (s.localPort != localPort || s.localNode != localNode) s.lastTransaction = 0;
    s.localNode = localNode;
    s.localPort = localPort;
    s.clockMs = 0;
    detail::disconnect(s);
}

inline Event tick(State &s, uint64_t nowMs) {
    if (nowMs < s.clockMs) return Event::Stale;
    s.clockMs = nowMs;
    bool expired = false;
    for (auto &request : s.requests) {
        if (request.tx && nowMs - request.started >= request.waitMs) {
            request = {};
            expired = true;
        }
    }
    return expired ? Event::Timeout : Event::Ignored;
}

// Register an actual transaction observed by the owner. This does no TX.
// Use a fresh local port before reusing a transaction number.
inline bool expect(State &s, uint16_t message, uint16_t transaction,
                   uint64_t nowMs, uint32_t timeoutMs) {
    if (!s.hello || !s.uim.port || !detail::portOK(s.localPort) || !timeoutMs ||
        transaction <= s.lastTransaction || nowMs < s.clockMs ||
        (message != kCardStatus && message != kSlotStatus)) return false;
    tick(s, nowMs);
    const bool card = message == kCardStatus;
    auto &request = s.requests[card ? 0 : 1];
    if (request.tx) return false;
    request = {nowMs, timeoutMs, s.generation, s.sample, transaction};
    s.lastTransaction = transaction;
    if (card) s.cards = {};
    else s.slots = {};
    return true;
}

// One complete QRTR v1 datagram, either unpadded or with 4-byte alignment.
// A transport queue must tag frames with the generation captured at ingress,
// and discard queued frames on disconnect. No fragment concatenation here.
inline Event feed(State &s, const void *frame, size_t bytes, uint64_t nowMs,
                  uint32_t observedGeneration) {
    using namespace detail;
    if (observedGeneration != s.generation || nowMs < s.clockMs) return Event::Stale;
    if (!s.generation || !frame || bytes < 32 || bytes > kMaxFrame ||
        s.localNode >= kControl) return Event::Invalid;
    const auto *hdr = static_cast<const uint8_t *>(frame);
    const uint32_t type = u32(hdr + 4), from = u32(hdr + 8), port = u32(hdr + 12);
    const uint32_t size = u32(hdr + 20), destination = u32(hdr + 24), to = u32(hdr + 28);
    if (u32(hdr) != 1 || !size || size > kMaxPayload || u32(hdr + 16) > 1 ||
        (bytes - 32 != size && bytes - 32 != ((size + 3u) & ~3u)) ||
        from >= kControl || from == s.localNode) return Event::Invalid;
    if (destination != s.localNode && destination != kBroadcast) return Event::Ignored;
    const auto *p = hdr + 32;
    // Do not consume an unrelated timeout when parsing another transaction.
    s.clockMs = nowMs;
    if (type == 1) {
        if (!s.hello || !s.uim.port || from != s.uim.node || port != s.uim.port ||
            destination != s.localNode || !portOK(to) || to != s.localPort) return Event::Ignored;
        return qmi(s, p, size);
    }
    if (type != 2 && type != 3 && type != 4 && type != 5 && type != 6 && type != 8)
        return Event::Ignored;
    if (to != kControl || port != kControl || size < 4 || u32(p) != type)
        return Event::Invalid;
    if (type == 4 || type == 5) {
        if (size != 20) return Event::Invalid;
        return server(s, p, from, type == 4);
    }
    if (type == 6) {
        if ((size != 12 && size != 20) || u32(p + 4) != from || !portOK(u32(p + 8)))
            return Event::Invalid;
        for (auto &e : s.servers) {
            if (e.port && e.node == from && e.port == u32(p + 8)) {
                e = {};
                return choose(s);
            }
        }
        return Event::Ignored;
    }
    if (size != 4 && size != 20) return Event::Invalid;
    if (type == 2) {
        if (s.hello && from == s.peer) return Event::Ignored;
        if (s.hello) disconnect(s);
        for (auto &e : s.servers) if (e.node != from) e = {};
        s.hello = true;
        s.peer = from;
        choose(s);
        return Event::Hello;
    }
    if (s.hello && s.peer != from) return Event::Stale;
    disconnect(s);
    return Event::Bye;
}

inline Event feed(State &s, const void *frame, size_t bytes, uint64_t nowMs) {
    return feed(s, frame, bytes, nowMs, s.generation);
}
} // namespace plrmpss
