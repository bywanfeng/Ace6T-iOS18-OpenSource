// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-only deterministic fixtures. No files, device APIs, subscriber data or packet logs.
#include "mpss-fixtures.hpp"

static void discovery() {
    State s{};
    CHECK(rx(s, control(2)) == Event::Invalid);
    reset(s, ap, client);
    CHECK(!expect(s, 47, 1, 0, 50));
    for (unsigned i = 0; i < 32; ++i) CHECK(rx(s, control(4, 100 + i, 1, 100 + i)) == Event::Ignored);
    CHECK(rx(s, control(4)) == Event::Ignored && !s.uim.port);
    CHECK(!expect(s, 47, 1, 0, 50));
    CHECK(rx(s, control(2)) == Event::Hello && s.uim.port == service);
    const auto first = s.generation;
    CHECK(expect(s, 47, 1, 0, 50));
    CHECK(rx(s, control(2)) == Event::Ignored && s.generation == first);
    CHECK(rx(s, control(4)) == Event::Ignored && s.generation == first);
    CHECK(rx(s, control(5, 11, 2)) == Event::Ignored && s.uim.port == service);
    CHECK(rx(s, control(5, 11, 1, service, peer + 1)) == Event::Stale);
    CHECK(rx(s, control(4, 11, 1, service + 1)) == Event::Server);
    CHECK(s.uim.port == service + 1 && s.generation != first && !s.requests[0].tx);
    CHECK(rx(s, control(5)) == Event::Ignored);
    CHECK(rx(s, control(4, 99, 1, service + 1)) == Event::Removed && !s.uim.port);
    CHECK(rx(s, control(4, 11, 0x101, 301)) == Event::Server);
    CHECK(rx(s, control(4, 11, 0x001, 302)) == Event::Server && s.uim.port == 302);
    CHECK(rx(s, control(6, 0, 0, 302)) == Event::Server && s.uim.port == 301);
    CHECK(rx(s, control(5, 11, 0x101, 301)) == Event::Removed && !s.uim.port);
    CHECK(rx(s, control(4)) == Event::Server);
    CHECK(rx(s, control(3, 0, 0, 0, peer + 1)) == Event::Stale && s.hello);
    CHECK(rx(s, control(3)) == Event::Bye && !s.hello && !s.uim.port);
    CHECK(rx(s, control(4)) == Event::Ignored);
    CHECK(rx(s, control(5)) == Event::Ignored);
    CHECK(rx(s, control(2)) == Event::Hello && !s.uim.port);
    for (unsigned i = 0; i < 32; ++i) CHECK(rx(s, control(4, 100 + i, 1, 100 + i)) == Event::Ignored);
    CHECK(rx(s, control(4)) == Event::Server && s.uim.port == service);
    for (unsigned i = 1; i < kMaxServers; ++i)
        CHECK(rx(s, control(4, 11, (i << 8) + 1, 300 + i)) == Event::Ignored);
    CHECK(rx(s, control(4, 11, 0x501, 305)) == Event::Invalid && s.uim.port == service);
    CHECK(rx(s, control(2, 0, 0, 0, peer + 1)) == Event::Hello && !s.uim.port);
    CHECK(rx(s, control(4)) == Event::Stale);
    CHECK(rx(s, control(8, 0, 0, 0, peer + 1)) == Event::Bye && !s.hello);
    CHECK(rx(s, packet(2, {2,0,0,0}, peer, kControl, kControl)) == Event::Hello);
}

static void statuses() {
    State s = online();
    CHECK(expect(s, 0x2f, 1, 1, 99));
    CHECK(expect(s, 0x47, 2, 2, 99));
    CHECK(rx(s, report(0x47, onlyTwo, 2), 3) == Event::Slots);
    CHECK(s.slots.count == 2 && s.slots.present == 2 && s.slots.absent == 1 && s.slots.active == 2);
    CHECK(!s.cards.count && s.slots.logical[1] == 1 && !s.slots.logical[0]);
    CHECK(rx(s, report(0x2f, cards({card(7), emptyCard})), 4) == Event::Cards);
    CHECK(s.cards.count == 2 && s.cards.present == 1 && s.cards.absent == 2 && s.cards.ready == 1);
    CHECK(s.slots.present == 2 && s.cards.apps == 1 && !s.cards.pin && !s.cards.blocked);
    CHECK(rx(s, report(0x32, cards({emptyCard, card(2, 2, 1, 17)})), 5) == Event::Cards);
    CHECK(s.cards.present == 2 && s.cards.absent == 1 && s.cards.pin == 2 && !s.cards.ready);
    CHECK(rx(s, report(0x32, cards({card(3), card(5)})), 5) == Event::Cards);
    CHECK(s.cards.blocked == 3 && !s.cards.ready);
    CHECK(rx(s, report(0x32, cards({card(7, 2, 4), card(7, 2, 1)})), 5) == Event::Cards);
    CHECK(s.cards.blocked == 1 && s.cards.pin == 2 && !s.cards.ready);
    Bytes universal = card(7);
    universal[1] = 1; universal[13] = 1;
    CHECK(rx(s, report(0x32, cards({universal, card(7, 5)})), 5) == Event::Cards);
    CHECK(s.cards.pin == 1 && !s.cards.ready && s.cards.other == 2);
    Bytes multi = card(1, 5, 0, 32);
    multi[5] = 2; append(multi, appReady);
    CHECK(rx(s, report(0x32, cards({multi, card(7, 1)})), 6) == Event::Cards);
    CHECK(s.cards.present == 3 && s.cards.ready == 3 && s.cards.other == 1);
    CHECK(rx(s, report(0x32, cards({noApp, {2,0,0,0,2,0}})), 6) == Event::Cards);
    CHECK(s.cards.present == 1 && !s.cards.apps && !s.cards.absent && s.cards.error == 2);
    CHECK(rx(s, report(0x32, cards({emptyCard, emptyCard})), 7) == Event::Cards);
    CHECK(s.cards.absent == 3 && !s.cards.present && !s.cards.ready);
    Bytes physical = onlyTwo;
    physical[1] = 2; physical[5] = 1; physical[9] = 2;
    CHECK(rx(s, report(0x48, physical), 7) == Event::Slots);
    CHECK(s.slots.active == 3 && s.slots.present == 3 && s.slots.logical[0] == 2);
    physical[1] = 0; physical[9] = 0;
    CHECK(rx(s, report(0x48, physical), 8) == Event::Slots);
    CHECK(s.slots.unknown == 1 && s.slots.present == 2 && !s.slots.absent && !s.slots.logical[0]);
    CHECK(rx(s, control(5), 8) == Event::Removed && !s.cards.count && !s.slots.count);
}

static void timing() {
    State s = online();
    const auto valid = report(0x2f, cards({card(7)}));
    CHECK(rx(s, valid) == Event::Stale && !s.cards.count);
    CHECK(!expect(s, 0x2f, 0, 0, 10) && !expect(s, 0x46, 1, 0, 10));
    CHECK(!expect(s, 0x2f, 1, 0, 0) && expect(s, 0x2f, 1, 0, 10));
    CHECK(!expect(s, 0x2f, 2, 1, 10));
    CHECK(!expect(s, 0x47, 1, 2, 10));
    CHECK(rx(s, report(0x47, onlyTwo), 3) == Event::Stale);
    CHECK(rx(s, report(0x2f, cards({emptyCard}), 2), 4) == Event::Stale);
    CHECK(rx(s, valid, 3) == Event::Stale);
    CHECK(tick(s, 9) == Event::Ignored);
    CHECK(rx(s, valid, 10) == Event::Timeout && !s.cards.count);
    CHECK(!expect(s, 0x2f, 1, 11, 10));
    CHECK(expect(s, 0x2f, 2, 11, 10) && expect(s, 0x47, 3, 11, 20));
    CHECK(rx(s, report(0x47, onlyTwo, 99), 21) == Event::Stale);
    CHECK(tick(s, 21) == Event::Timeout && tick(s, 21) == Event::Ignored);
    CHECK(rx(s, report(0x47, onlyTwo, 3), 30) == Event::Slots && s.slots.count);
    CHECK(rx(s, report(0x47, onlyTwo, 3), 31) == Event::Stale);
    CHECK(expect(s, 0x47, 4, 32, 10) && !s.slots.count);
    CHECK(rx(s, qmi(2, 4, 0x47, failure), 33) == Event::Failure && !s.slots.count);
    CHECK(rx(s, report(0x47, onlyTwo, 4), 34) == Event::Stale);
    CHECK(expect(s, 0x2f, 5, 35, 10));
    CHECK(rx(s, report(0x32, cards({emptyCard})), 36) == Event::Cards);
    CHECK(rx(s, report(0x2f, cards({card(7)}), 5), 37) == Event::Stale && s.cards.absent == 1);
    CHECK(expect(s, 0x2f, 6, 38, 10));
    const auto generation = s.generation;
    CHECK(rx(s, control(3), 39) == Event::Bye && !s.cards.count);
    CHECK(rx(s, control(2), 40) == Event::Hello && rx(s, control(4), 40) == Event::Server);
    CHECK(!expect(s, 0x2f, 6, 41, 10));
    CHECK(expect(s, 0x2f, 7, 41, 10));
    const auto good = report(0x2f, cards({card(7)}), 7);
    CHECK(feed(s, good.data(), good.size(), 42, generation) == Event::Stale);
    CHECK(rx(s, report(0x2f, cards({card(7)}), 6), 42) == Event::Stale && !s.cards.count);
    CHECK(rx(s, good, 43) == Event::Cards);
    reset(s, ap, client);
    CHECK(!s.cards.count && !s.hello && !s.uim.port && s.lastTransaction == 7);
    CHECK(rx(s, control(2)) == Event::Hello && rx(s, control(4)) == Event::Server);
    CHECK(expect(s, 0x2f, 65535, UINT64_MAX - 4, 10));
    CHECK(tick(s, UINT64_MAX) == Event::Ignored && tick(s, 1) == Event::Stale);
    CHECK(!expect(s, 0x47, 1, UINT64_MAX, 1));
    reset(s, ap, client + 1);
    CHECK(rx(s, control(2)) == Event::Hello && rx(s, control(4)) == Event::Server);
    CHECK(expect(s, 0x2f, 1, 0, 10) && rx(s, valid) == Event::Ignored);
}

static void malformed() {
    State s = online();
    const Bytes data = cards({emptyCard, card(7, 2, 2, 8)});
    const Bytes valid = report(0x2f, data);
    CHECK(expect(s, 0x2f, 1, 0, 100));
    CHECK(feed(s, nullptr, 0, 0) == Event::Invalid);
    CHECK(feed(s, nullptr, 32, 0) == Event::Invalid);
    CHECK(feed(s, valid.data(), size_t(-1), 0) == Event::Invalid);
    for (const auto &b : {valid, control(4), control(2)}) {
        for (size_t n = 0; n < b.size(); ++n) {
            Bytes shortFrame(b.begin(), b.begin() + n);
            CHECK(rx(s, shortFrame) == Event::Invalid && !s.cards.count);
        }
    }
    for (auto n : {0u, 1u, 0xffffffffu}) {
        auto b = valid;
        put32(b, 20, n);
        CHECK(rx(s, b) == Event::Invalid);
    }
    for (unsigned i : {0u, 8u, 12u, 16u, 24u, 28u}) {
        auto b = valid;
        put32(b, i, 1234);
        CHECK(rx(s, b) != Event::Cards && !s.cards.count);
    }
    for (unsigned i : {12u, 28u, 32u, 44u}) {
        auto b = control(5);
        put32(b, i, 1234);
        CHECK(rx(s, b) == Event::Invalid && s.uim.port == service);
    }
    CHECK(rx(s, control(4, 0)) == Event::Invalid && s.uim.port == service);
    for (uint32_t from : {ap, 0xfffffffeu, 0xffffffffu}) {
        CHECK(rx(s, control(4, 11, 2, service, from)) == Event::Invalid);
    }
    for (uint32_t port : {0u, 0xfffffffeu, 0xffffffffu})
        CHECK(rx(s, control(4, 11, 1, port)) == Event::Invalid);
    for (uint8_t flag : {0, 1, 3, 4}) {
        auto b = valid;
        b[32] = flag;
        CHECK(rx(s, b) == Event::Ignored && !s.cards.count);
    }
    auto b = valid;
    b[37]--;
    CHECK(rx(s, b) == Event::Invalid);
    b = valid;
    b[38] = 0xff;
    CHECK(rx(s, b) == Event::Invalid);
    b = valid;
    b.resize(((b.size()+3) & ~size_t(3))+1);
    CHECK(rx(s, b) == Event::Invalid);
    for (const auto &extra : {Bytes{0}, Bytes{0,0}, Bytes{7,1,0}, Bytes{1,0xff,0xff},
                              tlv(0x10, data), ok, failure}) {
        Bytes tags = ok;
        append(tags, tlv(0x10, data)); append(tags, extra);
        CHECK(rx(s, qmi(2,1,47,tags)) == Event::Invalid && !s.cards.count);
    }
    for (const auto &bad : {Bytes{}, ok, tlv(0x10, data), tlv(2, {0,0,0}), tlv(2, {1,0,0,0}),
                            tlv(2, {2,0,1,0}), tlv(2,{0,0,1,0})})
        CHECK(rx(s, qmi(2,1,47,bad)) == Event::Invalid && !s.cards.count);
    CHECK(rx(s, qmi(4,0,0x32,ok)) == Event::Invalid);
    for (size_t n = 0; n < data.size(); ++n)
        CHECK(rx(s, report(0x2f, Bytes(data.begin(),data.begin()+n))) == Event::Invalid);
    for (size_t n = 0; n < onlyTwo.size(); ++n)
        CHECK(rx(s, report(0x48, Bytes(onlyTwo.begin(),onlyTwo.begin()+n))) == Event::Invalid);
    CHECK(s.requests[0].tx == 1 && !s.cards.count && !s.slots.count);
    for (unsigned i : {0u, 1u, 5u, 6u, 7u, 12u, 13u, 14u, 17u}) {
        Bytes item = card(7);
        item[i] = 0xff;
        CHECK(rx(s, report(0x2f, cards({item}))) == Event::Invalid);
    }
    for (unsigned i : {0u, 1u, 5u, 11u, 15u, 19u, 20u}) {
        auto slot = onlyTwo;
        slot[i] = 0x7f;
        CHECK(rx(s, report(0x48, slot)) == Event::Invalid);
    }
    Bytes m = onlyTwo;
    m[5] = 1; m[9] = 1;
    CHECK(rx(s, report(0x48, m)) == Event::Invalid);
    m = onlyTwo;
    m.push_back(0);
    CHECK(rx(s, report(0x48, m)) == Event::Invalid);
    Bytes noSlots{0};
    CHECK(rx(s, report(0x48, noSlots)) == Event::Invalid);
    CHECK(rx(s, report(0x2f, cards({}))) == Event::Invalid);
    CHECK(rx(s, report(0x2f, cards({card(7, 2, 2, 33)}))) == Event::Invalid);
    CHECK(rx(s, report(0x2f, cards({{0,0,0,0,0,1}}))) == Event::Invalid);
    b = valid;
    b.resize((b.size()+3) & ~size_t(3));
    CHECK(rx(s, b) == Event::Cards && s.cards.present == 2 && s.cards.ready == 2);
    b = data; b.push_back(0);
    CHECK(rx(s, report(0x32,b)) == Event::Invalid && s.cards.ready == 2);
    CHECK(expect(s, 47, 2, 0, 10));
    Bytes tags = tlv(0x10, cards({card(7)}));
    append(tags, failure);
    CHECK(rx(s, qmi(2,2,47,tags)) == Event::Failure && !s.cards.ready && !s.cards.count);
    // Even a valid unsolicited indication belongs only to the current client endpoint.
    reset(s, ap, 0);
    CHECK(rx(s, control(2)) == Event::Hello && rx(s, control(4)) == Event::Server);
    CHECK(!expect(s, 47, 1, 0, 10) && rx(s, report(0x48,onlyTwo)) == Event::Ignored);
    reset(s, ap, client);
    CHECK(rx(s, control(4,11,1,service,peer+1)) == Event::Ignored);
    CHECK(rx(s, control(2)) == Event::Hello && !s.uim.port);
    CHECK(rx(s, control(4)) == Event::Server);
    CHECK(rx(s, report(0x48,onlyTwo)) == Event::Slots && s.slots.present == 2);
    Bytes opaque = onlyTwo;
    opaque[21] = 0xfe;
    opaque[22] = 0xfd;
    opaque[23] = 0xfc;
    CHECK(rx(s, report(0x48,opaque)) == Event::Slots && s.slots.present == 2 && s.slots.active == 2);
    CHECK(rx(s, control(4,11,2,service)) == Event::Server && !s.slots.count);
    CHECK(rx(s, control(5,11,1,service)) == Event::Ignored && s.uim.instance == 2);
}

static void boundaries() {
    State s = online();
    Bytes eight(8, 0xff);
    eight.push_back(8);
    Bytes full{1,0,0,0,0,8};
    for (unsigned j = 0; j < 8; ++j) append(full, appReady);
    for (unsigned i = 0; i < 8; ++i) append(eight, full);
    CHECK(eight.size() > 480);
    CHECK(rx(s, report(0x32,eight)) == Event::Cards && s.cards.ready == 0xff);
    eight[8] = 9;
    CHECK(rx(s, report(0x32,eight)) == Event::Invalid);
    eight[8] = 8; eight[14] = 9;
    CHECK(rx(s, report(0x32,eight)) == Event::Invalid);
    Bytes body = tlv(0x10, onlyTwo);
    const auto extra = kMaxPayload - body.size() - 7 - 3;
    append(body, tlv(0x71, Bytes(extra, 0xab)));
    Bytes b = qmi(4,0,0x48,body);
    CHECK(b.size() == kMaxFrame);
    b.insert(b.begin(), 1);
    CHECK(feed(s, b.data()+1, kMaxFrame, 0) == Event::Slots && s.slots.present == 2);
    body = tlv(0x10, onlyTwo);
    append(body, tlv(0x71, Bytes(extra+1)));
    CHECK(rx(s, qmi(4,0,0x48,body)) == Event::Invalid);
    // Exhaust every individual octet in representative replies under ASan/UBSan.
    // Output has only position masks. Never print the packet or any opaque value.
    for (auto sample : {report(0x2f,cards({card(7,2,2,10),card(2)})), report(0x47,onlyTwo)}) {
        State base = online();
        CHECK(expect(base, sample[35], 1, 0, 10));
        for (size_t i = 0; i < sample.size(); ++i) {
            uint8_t original = sample[i];
            for (unsigned value = 0; value < 256; ++value) {
                sample[i] = uint8_t(value);
                State copy = base;
                const auto ev = rx(copy, sample);
                const auto &c = copy.cards;
                const auto &p = copy.slots;
                CHECK((ev == Event::Cards) == (c.count != 0));
                CHECK((ev == Event::Slots) == (p.count != 0));
                CHECK(c.count <= 8 && !(c.present & (c.absent | c.error)) && !(c.absent & c.error));
                CHECK((c.present | c.absent | c.error) == (1u << c.count) - 1);
                CHECK(!((c.pin | c.ready | c.blocked | c.apps | c.other) & ~c.present));
                CHECK(p.count <= 8 && !(p.present & (p.absent | p.unknown)) && !(p.absent & p.unknown));
                CHECK((p.present | p.absent | p.unknown) == (1u << p.count) - 1);
            }
            sample[i] = original;
        }
    }
}

int main() {
    discovery();
    statuses();
    timing();
    malformed();
    boundaries();
    std::printf("MPSS host model PASS, %u checks, state %zu bytes, payload cap %zu bytes\n",
                checks, sizeof(State), kMaxPayload);
    return 0;
}
