// SPDX-License-Identifier: BSD-2-Clause-Patent
// Offline, single-owner QMUX ingress for a single established read-only Link.
// No packet forwarding. Only local CTL replies have a wire representation.
#pragma once
#include "PlrMpssLink.hpp"

namespace plrmpss {
class Qmux {
public:
    Qmux() = default;
    Qmux(const Qmux &) = delete;
    Qmux &operator=(const Qmux &) = delete;
    static_assert(unsigned(Query::Card) == 0 && unsigned(Query::Slot) == 1 &&
                  unsigned(Query::Device) == 2 && unsigned(Query::Serving) == 3,
                  "audit any Link query index change");
    static constexpr unsigned channels = 4, capacity = 12;
    enum class Disposition : uint8_t { Invalid, Denied, Busy, Offline, Exhausted, Control, Queued };
    struct Reply {
        uint8_t bytes[24], length;
    };
    struct Completion {
        uint8_t channel, service, cid;
        uint16_t transaction; // host transaction, not the local QRTR transaction
        Query kind;
        Outcome outcome;
        Cards cards;
        Slots slots;
        Network network;
        bool identifierField;
    };

    // Link must outlive the binding. Never recycle an issued CID on the same
    // host stream. A new Qmux requires a fresh host stream with queues drained.
    bool bind(QueryState &port) {
        if (!available(port) || (link && link!=&port)) return false;
        if (connected()) {
            // An endpoint can disappear and be advertised again between
            // calls, even at the same numeric address. Refresh only stale
            // clients. Keep their host transactions for a one-shot Failure.
            if (boundUim==port.route(0) && boundDms==port.route(2) &&
                boundNas==port.route(3)) return false;
            reap();
        }
        link = &port;
        localNode = port.uim.localNode;
        localPort = port.uim.localPort;
        session = port.uim.session;
        boundUim = port.route(0);
        boundDms = port.route(2);
        boundNas = port.route(3);
        peer = port.uim.peer;
        return true;
    }
    // The caller owns Link and its retry/expiry logic. We do not cancel a
    // transmitted request or lower Link::highWater when detaching.
    void detach() {
        link = nullptr;
        for (auto &c : clients) c = {};
        for (auto &w : waiting) w = {};
    }

    Disposition submit(unsigned channel, const uint8_t *p, size_t n,
                       uint32_t timeoutMs, Reply &out) {
        out = {};
        if (channel >= channels || !p || n < 12 || n > 17 || p[0] != 1 ||
            detail::u16(p + 1) != n - 1 || p[3] || p[6]) return Disposition::Invalid;
        if (!p[4]) return control(uint8_t(channel), p, n, out);
        if (n != 13 || detail::u16(p + 11) || !p[5] || p[5] == 0xff ||
            !detail::u16(p + 7) || !timeoutMs || timeoutMs > 30000) return Disposition::Invalid;
        const unsigned i = query(p[4], detail::u16(p + 9));
        if (i >= 4) return Disposition::Denied;
        if (!connected()) return Disposition::Offline;
        auto *c = lookup(channel, p[4], p[5]);
        if (!c) return Disposition::Denied;
        if (!matches(*c, i)) return Disposition::Offline;
        const uint16_t transaction = detail::u16(p + 7);
        if (waiting[i].cid) return Disposition::Busy;
        for (const auto &w : waiting)
            if (w.cid == c->cid && w.transaction == transaction) return Disposition::Busy;
        if (link->highWater == 0xffff) return Disposition::Exhausted;
        const auto wireTx = uint16_t(link->highWater + 1);
        if (!link->request(Query(i), wireTx, timeoutMs)) return Disposition::Busy;
        waiting[i] = {transaction, wireTx, c->cid, c->channel, c->service};
        return Disposition::Queued;
    }

    // Trusted owner demultiplexes by channel/service/cid. Return each result
    // once. A notification superseding a request never carries an answer.
    bool take(Query kind, Completion &out) {
        out = {};
        const unsigned i = unsigned(kind);
        if (i >= 4 || !waiting[i].cid || !connected()) return false;
        auto &w = waiting[i];
        auto *c = lookup(w.channel, w.service, w.cid);
        const auto &job = link->jobs[i];
        Outcome result = job.state;
        if (!c || !matches(*c, i) || job.transaction != w.wireTx || result == Outcome::Empty) {
            result = Outcome::Failure;
        } else if (result == Outcome::Queued || result == Outcome::Waiting) {
            return false;
        }
        out.channel = w.channel;
        out.service = w.service;
        out.cid = w.cid;
        out.transaction = w.transaction;
        out.kind = kind;
        out.outcome = result;
        w = {};
        if (result == Outcome::Answer) {
            switch (kind) {
            case Query::Card: out.cards = link->uim.cards; break;
            case Query::Slot: out.slots = link->uim.slots; break;
            case Query::Serving: out.network = link->network; break;
            case Query::Device: out.identifierField = link->identifierField; break;
            }
        }
        return true;
    }

private:
    struct Client {
        Endpoint remote;
        uint32_t route;
        uint8_t cid, channel, service;
    };
    struct Pending {
        uint16_t transaction, wireTx;
        uint8_t cid, channel, service;
    };
    QueryState *link{};
    uint32_t localNode{}, localPort{}, session{}, peer{};
    uint32_t boundUim{}, boundDms{}, boundNas{};
    Client clients[capacity]{};
    Pending waiting[4]{};
    uint8_t issued{};

    static unsigned first(uint8_t service) {
        return service == 11 ? 0 : service == 2 ? 2 : service == 3 ? 3 : 4;
    }
    static unsigned query(uint8_t service, uint16_t message) {
        unsigned i = first(service);
        if (!i && message == 0x47) i = 1;
        const uint16_t expected = i == 0 ? 0x2f : i == 1 ? 0x47 : i == 2 ? 0x25 : 0x24;
        return i < 4 && expected == message && QueryState::message(i) == message ? i : 4;
    }
    static bool available(const QueryState &p) {
        uint64_t when;
        return p.open && !p.broken && p.helloSent && p.uim.hello && p.uim.session &&
               detail::portOK(p.uim.localPort) && p.uim.localNode < kControl &&
               p.uim.peer < kControl && p.uim.peer != p.uim.localNode && p.hostTime(when);
    }
    bool connected() {
        if (!link) return false;
        if (available(*link) && localNode == link->uim.localNode && localPort == link->uim.localPort &&
            peer == link->uim.peer && session == link->uim.session) return true;
        detach();
        return false;
    }
    bool matches(const Client &c, unsigned i) const {
        return c.route == link->route(i) && c.remote.node == peer && detail::portOK(c.remote.port) &&
               detail::same(c.remote, link->dest(i));
    }
    void reap() {
        for (auto &c : clients)
            if (c.cid && !matches(c, first(c.service))) c = {};
    }
    Client *lookup(unsigned channel, uint8_t service, uint8_t cid) {
        for (auto &c : clients)
            if (c.cid && c.cid == cid && c.channel == channel && c.service == service) return &c;
        return nullptr;
    }
    static Disposition answer(Reply &out, uint8_t tx, uint8_t message,
                              uint8_t service, uint8_t cid, uint8_t error) {
        out = {{1, uint8_t(error ? 18 : 23), 0, 0x80, 0, 0, 1, tx, message, 0,
                uint8_t(error ? 7 : 12), 0, 2, 4, 0, uint8_t(error != 0), 0, error, 0},
               uint8_t(error ? 19 : 24)};
        if (!error) {
            out.bytes[19] = 1;
            out.bytes[20] = 2;
            out.bytes[22] = service;
            out.bytes[23] = cid;
        }
        return Disposition::Control;
    }
    Disposition control(uint8_t channel, const uint8_t *p, size_t n, Reply &out) {
        const uint8_t tx = p[7], message = p[8];
        if (!tx || p[5] || detail::u16(p + 10) != n - 12) return Disposition::Invalid;
        if (p[9] || (message != 0x22 && message != 0x23)) return Disposition::Denied;
        const bool allocate = message == 0x22;
        if (n != (allocate ? 16u : 17u) || p[12] != 1 ||
            detail::u16(p + 13) != n - 15) return Disposition::Invalid;
        const uint8_t service = p[15];
        const unsigned i = first(service);
        if (i >= 4) return answer(out, tx, message, service, 0, 31);
        if (!connected()) return Disposition::Offline;
        if (!allocate) {
            auto *c = lookup(channel, service, p[16]);
            if (!c) return answer(out, tx, message, service, 0, 7);
            for (const auto &w : waiting) if (w.cid == c->cid) return Disposition::Busy;
            *c = {};
            return answer(out, tx, message, service, p[16], 0);
        }
        const Endpoint ep = link->dest(i);
        if (ep.node != peer || !detail::portOK(ep.port)) return Disposition::Offline;
        reap();
        for (auto &c : clients) {
            if (c.cid || issued == 254) continue;
            c = {ep, link->route(i), ++issued, channel, service};
            return answer(out, tx, message, service, c.cid, 0);
        }
        return answer(out, tx, message, service, 0, 5);
    }
};
static_assert(sizeof(Qmux) <= 320, "bounded local QMUX state");
} // namespace plrmpss
