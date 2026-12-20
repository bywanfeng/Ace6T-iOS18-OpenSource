// SPDX-License-Identifier: BSD-2-Clause-Patent
// Single-owner, preallocated MPSS IPCRTR client. No MMIO, PAS, modem mode,
// provisioning or network control. This code is linked only into offline tests.
#pragma once
#include "PlrMpssGlink.h"
#include "PlrMpssProtocol.hpp"

namespace plrmpss {
enum class Query : uint8_t { Card, Slot, Device, Serving };
enum class Outcome : uint8_t { Empty, Queued, Waiting, Answer, Failure, Timeout, Indication };
struct Request {
    Outcome state;
    uint16_t transaction;
    uint32_t deadlineMs;
    uint64_t began;
};
struct Network {
    bool valid;
    uint8_t registration, csAttach, psAttach;
};
// Shared query state. Only one transport owns IPCRTR.
struct QueryState {
    bool open, helloSent, broken;
    State uim;
    Endpoint dms, nas;
    uint32_t dmsGeneration, nasGeneration;
    Request jobs[4];
    bool identifierField;
    Network network;
    uint16_t highWater;
    uint64_t now;
    // The legacy RAM Link uses its own poll time. Owner installs this guard
    // at attach, before QMUX can see a route. Only the serial worker calls it.
    const void *guardContext{};
    bool (*guard)(const void *,uint64_t &){};
    bool hostTime(uint64_t &when) const {
        when=now;
        return guard ? guardContext && guard(guardContext,when) : !guardContext;
    }
    static uint16_t message(unsigned i) {
        return i == 0 ? kCardStatus : i == 1 ? kSlotStatus : i == 2 ? 0x25 : 0x24;
    }
    Endpoint dest(unsigned i) const { return i < 2 ? uim.uim : i == 2 ? dms : nas; }
    uint32_t route(unsigned i) const {
        return i < 2 ? uim.generation : i == 2 ? dmsGeneration : nasGeneration;
    }
    void clear(unsigned i) {
        jobs[i] = {};
        if (i == 0) uim.cards = {};
        if (i == 1) uim.slots = {};
        if (i == 2) identifierField = false;
        if (i == 3) network = {};
    }
    void setExtra(unsigned i, Endpoint ep) {
        auto &destSlot = i == 2 ? dms : nas;
        if (detail::same(destSlot,ep)) return;
        clear(i);
        destSlot = ep;
        auto &version = i == 2 ? dmsGeneration : nasGeneration;
        version = detail::next(version);
    }
    void clearExtras() {
        setExtra(2,{}); setExtra(3,{});
    }
    // Apply a parsed UIM event to the host-facing jobs. A queued job has no
    // wire transaction yet and can be sent against the new sample. A sent
    // job or unread Answer from the prior sample must never publish as fresh.
    bool finishUim(unsigned i, Event event, bool indication) {
        if (event == Event::Conflict ||
            (indication && (event == Event::Cards || event == Event::Slots))) {
            const auto result = event == Event::Conflict ? Outcome::Failure : Outcome::Indication;
            for (unsigned k=0;k<2;++k) {
                auto &out = jobs[k].state;
                if (out == Outcome::Waiting || out == Outcome::Answer ||
                    (i == k && out == Outcome::Empty)) out = result;
            }
            return true;
        }
        if (event == Event::Failure) jobs[i].state = Outcome::Failure;
        else if (event == Event::Cards || event == Event::Slots) jobs[i].state = Outcome::Answer;
        else return false;
        return true;
    }
    // DMS/NAS retain only small result categories. In particular there is
    // no return path for the contents of a Get IDs response.
    void parse(unsigned i, const uint8_t *p, unsigned size) {
        using namespace detail;
        auto &job = jobs[i];
        if (job.state != Outcome::Waiting || size < 7 || p[0] != 2 ||
            u16(p + 1) != job.transaction || u16(p + 3) != message(i) || u16(p + 5) != size - 7)
            return;
        Cursor c{p + 7, size - 7};
        bool result = false, payload = false, failure = false;
        Network candidate{};
        while (c.remaining) {
            const auto *tag = c.take(3);
            if (!tag) return;
            const unsigned n = u16(tag + 1);
            const auto *v = c.take(n);
            if (!v) return;
            if (tag[0] == 2) {
                if (result || n != 4 || u16(v) > 1 ||
                    ((u16(v) == 0) != (u16(v + 2) == 0))) return;
                result = true;
                failure = u16(v) != 0;
            } else if (i == 2 && tag[0] == 0x11) {
                if (payload || !n || n > 15) return;
                payload = true;
            } else if (i == 3 && tag[0] == 1) {
                if (payload || n < 5 || n != 5u + v[4] || v[0] > 4 || v[1] > 2 || v[2] > 2) return;
                candidate = {true, v[0], v[1], v[2]};
                payload = true;
            }
        }
        if (!result || (!failure && i == 3 && !payload)) return;
        if (i == 2) identifierField = !failure && payload;
        if (i == 3 && !failure) network = candidate;
        job.state = failure ? Outcome::Failure : Outcome::Answer;
    }
    bool request(Query kind, uint16_t tx, uint32_t timeoutMs) {
        const unsigned i = unsigned(kind);
        uint64_t when{};
        if (i >= 4 || !open || broken || !helloSent || !uim.hello || !dest(i).port ||
            !timeoutMs || tx <= highWater || jobs[i].state == Outcome::Queued ||
            jobs[i].state == Outcome::Waiting || !hostTime(when)) return false;
        clear(i);
        highWater = tx;
        jobs[i] = {Outcome::Queued, tx, timeoutMs, when};
        return true;
    }
};
struct Link : QueryState {
    static constexpr unsigned kStorage = 2048 * 5 + 8192 * 3 + 17408 * 2;
    PlrMpssGlink *wire;
    PlrMpssGlinkChannel *channel;
    unsigned pendingAcks;
    uint32_t ack[10];
    uint8_t storage[kStorage];

    static void put(uint8_t *b, uint32_t n) {
        for (unsigned i = 0; i < 4; ++i) b[i] = uint8_t(n >> (8 * i));
    }
    static void wipe(uint8_t *p, size_t size) {
        volatile uint8_t *data = p;
        while (size--) *data++ = 0;
    }
    void resetSession() {
        reset(uim, uim.localNode, uim.localPort);
        clear(0); clear(1); clearExtras();
        helloSent = false;
        pendingAcks = 0;
        wipe(storage, kStorage);
    }
    static void state(void *ctx, PlrMpssGlinkChannel *, int up) {
        auto &self = *static_cast<Link *>(ctx);
        if (self.open != bool(up)) self.resetSession();
        self.open = up;
    }
    // This owner requires fresh FIFOs supplied by its caller. Never invoke
    // GLINK initialization on a live channel inherited from another owner.
    bool attach(PlrMpssGlink &g, uint32_t node, uint32_t client) {
        if (wire || node >= kControl || !detail::portOK(client) || g.broken) return false;
        const PlrMpssGlinkClient callbacks{state, receive};
        channel = plr_mpss_glink_channel(&g, "IPCRTR", 17408, 10, storage, &callbacks, this, 1);
        if (!channel) return false;
        wire = &g;
        reset(uim, node, client);
        return true;
    }
    void service(unsigned i, unsigned op, const uint8_t *p, unsigned from) {
        using namespace detail;
        auto &ep = i == 2 ? dms : nas;
        if (op == 6) {
            if (ep.port && ep.node == from && ep.port == u32(p + 8)) setExtra(i,{});
            return;
        }
        const unsigned id = u32(p + 4), number = i == 2 ? 2 : 3;
        const Endpoint candidate{from, u32(p + 16), u32(p + 8)};
        if (!portOK(candidate.port) || u32(p + 12) != from || !id) return;
        if (op == 5 || id != number) {
            if ((op == 5 && id == number && same(candidate, ep)) ||
                (op == 4 && ep.node == from && ep.port == candidate.port)) setExtra(i,{});
        } else setExtra(i,candidate);
    }
    void ingest(const uint8_t *p, unsigned n) {
        using namespace detail;
        if (broken || !open || n < 32 || n > kMaxFrame) return;
        const auto old = uim.generation;
        const auto previousPeer = uim.peer;
        const bool hadPeer = uim.hello;
        const auto event = feed(uim, p, n, now);
        if (event == Event::Invalid || event == Event::Stale) return;
        if (old != uim.generation) {
            clear(0); clear(1);
            pendingAcks = 0;
        }
        if (event == Event::Bye || (hadPeer && previousPeer != uim.peer)) {
            clearExtras(); helloSent = false;
        }
        if (event == Event::Hello) {
            if (dms.node != uim.peer) setExtra(2,{});
            if (nas.node != uim.peer) setExtra(3,{});
        }
        const auto kind = u32(p + 4), from = u32(p + 8), src = u32(p + 12);
        if (u32(p + 24) != uim.localNode && u32(p + 24) != kBroadcast) return;
        if (kind == 4 || kind == 5 || kind == 6) {
            if (!uim.hello || from == uim.peer) {
                service(2, kind, p + 32, from);
                service(3, kind, p + 32, from);
            }
            return;
        }
        if (kind != 1 || !uim.hello || from != uim.peer || u32(p + 24) != uim.localNode ||
            u32(p + 28) != uim.localPort || !portOK(src) ||
            (src != uim.uim.port && src != dms.port && src != nas.port)) return;
        if (src == dms.port || src == nas.port) {
            parse(src == dms.port ? 2 : 3, p + 32, u32(p + 20));
        } else if (event == Event::Cards || event == Event::Slots ||
                   event == Event::Failure || event == Event::Conflict) {
            const auto msg = u16(p + 35);
            const unsigned i = (msg == kCardStatus || msg == 0x32) ? 0 : 1;
            finishUim(i,event,p[32]==4);
        }
        if (u32(p + 16)) {
            if (pendingAcks == 10) broken = true;
            else ack[pendingAcks++] = src;
        }
    }
    static void receive(void *ctx, PlrMpssGlinkChannel *, const uint8_t *data, uint32_t length) {
        auto &self = *static_cast<Link *>(ctx);
        self.ingest(data, length);
        // Only our own GLINK RX storage. No writes into caller-owned packet data.
        wipe(self.storage + (data - self.storage), length);
    }
    bool transmit(unsigned op, unsigned i = 0) {
        uint8_t pkt[52]{};
        const bool control = op != 1;
        put(pkt, 1); put(pkt + 4, op); put(pkt + 8, uim.localNode);
        put(pkt + 12, control ? kControl : uim.localPort);
        put(pkt + 20, control ? 20 : 7);
        put(pkt + 24, op == 2 ? kBroadcast : uim.peer);
        put(pkt + 28, control ? kControl : dest(i).port);
        if (control) {
            put(pkt + 32, op);
            if (op == 7) { put(pkt + 36, uim.peer); put(pkt + 40, ack[0]); }
        } else {
            put(pkt + 33, jobs[i].transaction);
            put(pkt + 35, message(i));
        }
        const int ret = plr_mpss_glink_send(wire, channel, pkt, control ? 52 : 40);
        if (ret != PlrMpssGlinkAgain && ret != PlrMpssGlinkOk) broken = true;
        return ret == PlrMpssGlinkOk;
    }
    bool poll(uint64_t currentMs) {
        if (!wire || broken || currentMs < now) return false;
        now = currentMs;
        for (auto &job : jobs)
            if ((job.state == Outcome::Queued || job.state == Outcome::Waiting) &&
                now - job.began >= job.deadlineMs) job.state = Outcome::Timeout;
        tick(uim, now);
        if (plr_mpss_glink_poll(wire) < 0 || wire->dropped || broken) {
            broken = true; open = false; resetSession(); return false;
        }
        if (!open) return true;
        if (!helloSent) {
            helloSent = transmit(2);
            if (!helloSent) return !broken;
        }
        while (pendingAcks) {
            if (!transmit(7)) return !broken;
            for (unsigned k = 1; k < pendingAcks; ++k) ack[k - 1] = ack[k];
            --pendingAcks;
        }
        // Preserve transaction order under back pressure even when the caller
        // asked for Slot before Card. A refused send never registers a request.
        for (unsigned attempt = 0; attempt < 4; ++attempt) {
            unsigned i = 4;
            for (unsigned k = 0; k < 4; ++k)
                if (jobs[k].state == Outcome::Queued &&
                    (i == 4 || jobs[k].transaction < jobs[i].transaction)) i = k;
            if (i == 4 || !transmit(1, i)) return !broken;
            auto &job = jobs[i];
            if (i < 2 && !expect(uim, message(i), job.transaction, now,
                                job.deadlineMs - uint32_t(now - job.began))) {
                broken = true; open = false; resetSession(); return false;
            }
            job.state = Outcome::Waiting;
        }
        return true;
    }
};
} // namespace plrmpss
