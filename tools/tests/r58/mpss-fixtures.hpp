// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-only deterministic fixtures. No files, device APIs, subscriber data or packet logs.
#pragma once
#include "PlrMpssProtocol.hpp"
#include <cstdio>
#include <cstdlib>
#include <vector>
using namespace plrmpss;
using Bytes = std::vector<uint8_t>;

static unsigned checks;
#define CHECK(x) do { ++checks; if (!(x)) { std::fprintf(stderr, "MPSS test line %d\n", __LINE__); std::abort(); } } while (0)

static constexpr uint32_t ap = 9, client = 0x5001, peer = 7, service = 0x700a;
static void put32(Bytes &b, size_t i, uint32_t v) {
    for (unsigned n = 0; n < 4; ++n) b.at(i + n) = uint8_t(v >> (8 * n));
}
static void append(Bytes &b, const Bytes &v) { b.insert(b.end(), v.begin(), v.end()); }
static void word(Bytes &b, uint16_t v) { b.push_back(uint8_t(v)); b.push_back(uint8_t(v >> 8)); }
inline Bytes packet(uint32_t kind, const Bytes &body, uint32_t node = peer, uint32_t from = service,
                    uint32_t to = client, uint32_t dst = ap) {
    Bytes b(32);
    put32(b, 0, 1); put32(b, 4, kind); put32(b, 8, node); put32(b, 12, from);
    put32(b, 20, uint32_t(body.size())); put32(b, 24, dst); put32(b, 28, to);
    append(b, body);
    return b;
}
inline Bytes control(uint32_t kind, uint32_t id = 11, uint32_t instance = 1,
                     uint32_t port = service, uint32_t node = peer) {
    Bytes b(20);
    put32(b, 0, kind);
    if (kind == 4 || kind == 5) {
        put32(b, 4, id); put32(b, 8, instance); put32(b, 12, node); put32(b, 16, port);
    } else if (kind == 6) { put32(b, 4, node); put32(b, 8, port); }
    return packet(kind, b, node, 0xfffffffe, 0xfffffffe, 0xffffffff);
}
inline Event rx(State &s, const Bytes &b, uint64_t now = 0) { return feed(s, b.data(), b.size(), now); }
inline State online() {
    State s{};
    reset(s, ap, client);
    CHECK(rx(s, control(2)) == Event::Hello);
    CHECK(rx(s, control(4)) == Event::Server);
    CHECK(s.hello && s.uim.node == peer && s.uim.port == service && s.uim.instance == 1);
    return s;
}
inline Bytes tlv(uint8_t tag, const Bytes &v) {
    Bytes b{tag};
    word(b, uint16_t(v.size())); append(b, v);
    return b;
}
inline Bytes qmi(uint8_t type, uint16_t tx, uint16_t msg, const Bytes &v) {
    Bytes b{type};
    word(b, tx); word(b, msg); word(b, uint16_t(v.size())); append(b, v);
    return packet(1, b);
}
static const Bytes ok{2,4,0, 0,0,0,0};
static const Bytes failure{2,4,0, 1,0,1,0};
inline Bytes report(uint16_t msg, const Bytes &data, uint16_t tx = 1) {
    Bytes body = tlv(0x10, data);
    if (msg == 0x32 || msg == 0x48) return qmi(4, 0, msg, body);
    append(body, ok); // TLVs may arrive out of order
    return qmi(2, tx, msg, body);
}
static const Bytes emptyCard{0,0,0,0,0,0};
static const Bytes noApp{1,0,0,0,0,0};
static const Bytes appReady{2,7,2,0,0,0, 0, 0,2,0,0,1,0,0};
inline Bytes cards(std::initializer_list<Bytes> records) {
    Bytes b(8, 0xff);
    b.push_back(uint8_t(records.size()));
    for (auto &r : records) append(b, r);
    return b;
}
inline Bytes card(uint8_t state, uint8_t kind = 2, uint8_t pin = 2, uint8_t opaque = 0) {
    Bytes b{1,0,0,0,0,1};
    Bytes app = appReady;
    app[0] = kind; app[1] = state; app[8] = pin; app[6] = opaque;
    app.insert(app.begin() + 7, opaque, 0xfe); // synthetic, skipped without decoding
    append(b, app);
    return b;
}
// Independent physical layout. Tray 2 is the only occupied one and is mapped to logical slot 1.
static const Bytes onlyTwo{2, 1,0,0,0, 0,0,0,0, 0xff,0,
                             2,0,0,0, 1,0,0,0, 1,3, 0xff,0xff,0xff};
