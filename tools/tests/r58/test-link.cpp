// SPDX-License-Identifier: BSD-2-Clause-Patent
// Two local shared-memory rings. No device, identifiers, firmware, or NV.
#include "mpss-fixtures.hpp"
#include "PlrMpssLink.hpp"
#include <algorithm>
#include <cstring>
static constexpr uint32_t devicePort = service + 2, servingPort = service + 3;
static uint64_t now = (uint64_t(1) << 40);
struct Ring {
    uint32_t head, tail;
    uint8_t data[16384];
    PlrMpssGlinkFifo fifo() { return {&head, &tail, data, sizeof data}; }
};
struct Harness {
    Ring a, b;
    PlrMpssGlink local, remote;
    Link link;
    uint8_t pool[Link::kStorage];
    PlrMpssGlinkChannel *other;
    std::vector<Bytes> sent;
    static void receive(void *ctx, PlrMpssGlinkChannel *, const uint8_t *p, uint32_t length) {
        static_cast<Harness *>(ctx)->sent.emplace_back(p, p + length);
    }
    void step() {
        CHECK(link.poll(++now));
        CHECK(plr_mpss_glink_poll(&remote) >= 0);
    }
    void send(const Bytes &b) {
        CHECK(plr_mpss_glink_send(&remote, other, b.data(), uint32_t(b.size())) == PlrMpssGlinkOk);
        step();
    }
    void setup() {
        plr_mpss_glink_init(&local, a.fifo(), b.fifo(), nullptr, nullptr);
        plr_mpss_glink_init(&remote, b.fifo(), a.fifo(), nullptr, nullptr);
        CHECK(!link.attach(local, kControl, client));
        CHECK(link.attach(local, ap, client));
        for (unsigned n = 0; n < 21; ++n) CHECK(link.poll(++now));
        CHECK(!link.open && !link.helloSent && sent.empty());
        const PlrMpssGlinkClient cb{nullptr, receive};
        other = plr_mpss_glink_channel(&remote, "IPCRTR", 17408, 10, pool, &cb, this, 0);
        CHECK(other);
        for (int i = 0; i < 20; ++i) step();
        CHECK(link.open && link.helloSent && sent.size() == 1 && sent[0] == packet(2, hello(), ap, kControl, kControl, kBroadcast));
        unsigned count[3]{};
        for (const auto &intent : other->remote) if (intent.valid) {
            CHECK(intent.size == 2048 || intent.size == 8192 || intent.size == 17408);
            ++count[intent.size == 2048 ? 0 : intent.size == 8192 ? 1 : 2];
        }
        CHECK(count[0] == 5 && count[1] == 3 && count[2] == 2);
        CHECK(!link.request(Query::Card, 1, 100));
    }
    static Bytes hello() { Bytes b(20); b[0] = 2; return b; }
    void discover() {
        send(control(4, 3, 1, servingPort));
        send(control(4, 2, 1, devicePort));
        for (unsigned n = 0; n < 32; ++n) send(control(4, 100 + n, 1, 600 + n));
        send(control(4));
        CHECK(!link.uim.hello && !link.request(Query::Device, 1, 1000));
        send(control(2));
        CHECK(link.uim.uim.port == service && link.uim.peer == peer && link.nas.port == servingPort);
    }
    void query() {
        CHECK(link.request(Query::Slot, 1, 100));
        CHECK(link.request(Query::Card, 2, 100));
        CHECK(link.request(Query::Device, 3, 100));
        CHECK(link.request(Query::Serving, 4, 100));
        CHECK(!link.request(Query::Slot, 5, 100));
        for (auto &intent : link.channel->remote) intent.busy = 1;
        step();
        CHECK(!link.uim.requests[1].tx && link.jobs[1].state == Outcome::Queued);
        for (auto &intent : link.channel->remote) intent.busy = 0;
        step();
        CHECK(sent.size() == 5);
        const uint16_t ids[] = {0x47, 0x2f, 0x25, 0x24};
        for (unsigned n = 1; n < 5; ++n) {
            const auto &frame = sent[n];
            auto *p = frame.data();
            CHECK(frame.size() == 40 && detail::u32(p + 20) == 7 && !p[32] && detail::u16(p + 33) == n);
            CHECK(detail::u16(p + 35) == ids[n - 1] && detail::u16(p + 37) == 0);
            CHECK(detail::u32(p + 28) == (n < 3 ? service : service + n - 1));
        }
        auto body = ok;
        append(body, tlv(1, {1, 1, 2, 2, 1, 8}));
        auto serving = qmi(2, 4, 0x24, body);
        put32(serving, 12, servingPort);
        put32(serving, 16, 1);
        send(serving);
        CHECK(link.network.valid && link.network.registration == 1 && link.network.psAttach == 2);
        CHECK(sent.size() == 6 && detail::u32(sent.back().data() + 4) == 7);
        body = ok;
        append(body, tlv(0x11, Bytes(15, 0xff))); // opaque length fixture, never a real ID
        auto device = qmi(2, 3, 0x25, body);
        put32(device, 12, devicePort);
        send(device);
        CHECK(link.identifierField && link.jobs[2].state == Outcome::Answer);
        send(report(0x2f, cards({card(7)}), 2));
        send(report(0x47, onlyTwo, 1));
        CHECK(link.uim.cards.ready == 1 && link.uim.slots.present == 2);
        for (auto &job : link.jobs) CHECK(job.state == Outcome::Answer);
        CHECK(std::all_of(link.storage, link.storage + Link::kStorage, [](uint8_t c) { return c == 0; }));
        auto old = link.uim.generation;
        send(control(5));
        CHECK(!link.uim.uim.port && !link.uim.cards.count && !link.uim.slots.count && old != link.uim.generation);
        send(control(4));
        CHECK(!link.request(Query::Card, 1, 25) && link.request(Query::Card, 5, 25));
        step();
        now += 26;
        send(report(0x2f, cards({card(7)}), 5));
        CHECK(link.jobs[0].state == Outcome::Timeout && !link.uim.cards.count);
        send(control(6, 0, 0, devicePort));
        CHECK(!link.dms.port && !link.identifierField && link.network.valid);
        send(control(3));
        CHECK(!link.network.valid && !link.uim.hello && !link.nas.port);
        send(control(2)); send(control(4));
        CHECK(link.request(Query::Card, 6, 50));
        step();
        send(qmi(2, 6, 0x2f, failure));
        CHECK(link.jobs[0].state == Outcome::Failure && !link.uim.cards.count);
        // A notification while waiting clears the pending tx, but is never
        // evidence of a response to it. A queued query keeps its own turn.
        CHECK(link.request(Query::Slot, 7, 100));
        send(report(0x48, onlyTwo));
        CHECK(link.jobs[1].state == Outcome::Waiting && !link.uim.slots.count);
        send(report(0x48, onlyTwo));
        CHECK(link.jobs[1].state == Outcome::Indication && link.uim.slots.present == 2);
        send(report(0x47, onlyTwo, 7));
        CHECK(link.jobs[1].state == Outcome::Indication);
        CHECK(link.request(Query::Card, 8, 100));
        step();
        step(); // consume remote RX_DONE for the request before injecting a fragment
        auto segmented = report(0x2f, cards({card(7)}), 8);
        fragment(segmented, 0, 24);
        CHECK(link.jobs[0].state == Outcome::Waiting && !link.uim.cards.count);
        fragment(segmented, 24, unsigned(segmented.size() - 24));
        CHECK(link.jobs[0].state == Outcome::Answer && link.uim.cards.ready == 1);
        CHECK(link.uim.requests[0].tx == 0);
        auto malformed = ok;
        append(malformed, tlv(1, {1, 2, 2, 2, 2, 8})); // truncated RAT list
        send(control(4, 3, 1, servingPort));
        CHECK(link.request(Query::Serving, 9, 100));
        step();
        auto bad = qmi(2, 9, 0x24, malformed);
        put32(bad, 12, servingPort);
        send(bad);
        CHECK(!link.network.valid && link.jobs[3].state == Outcome::Waiting);
        send(control(5, 3, 1, servingPort));
        CHECK(link.jobs[3].state == Outcome::Empty && !link.nas.port);
        CHECK(!link.poll(now - 2));
        CHECK(plr_mpss_glink_send(&remote, other, pool, 8177) == PlrMpssGlinkTooBig);
        send(Bytes(8176, 0xff));
        CHECK(!link.broken && link.uim.slots.present == 2);
        // A continuation without a first fragment must not reach the parser.
        step();
        CHECK(b.head == b.tail);
        const auto base = b.head;
        sendRaw(base, 12, 1, 8, 0);
        CHECK(!link.poll(++now) && link.broken && !link.uim.hello && !link.identifierField);
    }
    void fragment(const Bytes &frame, unsigned offset, unsigned n) {
        CHECK(b.head == b.tail && frame.size() >= n + offset);
        const unsigned base = b.head;
        sendRaw(base, offset ? 12 : 9, 1, n, unsigned(frame.size() - offset - n));
        for (unsigned i = 0; i < n; ++i) b.data[(base + 16 + i) & 16383] = frame[offset + i];
        b.head = ((b.head + 7) & ~7u) & 16383;
        step();
    }
    void sendRaw(unsigned base, unsigned cmd, unsigned intent, unsigned bytes, unsigned left) {
        Bytes raw(16 + bytes);
        put32(raw, 0, cmd | (uint32_t(other->lcid) << 16));
        put32(raw, 4, intent); put32(raw, 8, bytes); put32(raw, 12, left);
        for (unsigned i = 0; i < raw.size(); ++i) b.data[(base+i) & 16383] = raw[i];
        b.head = unsigned(base + raw.size()) & 16383;
    }
};
int main() {
    static Harness h{};
    h.setup();
    h.discover();
    h.query();
    std::printf("PASS MPSS GLINK over two RAM FIFOs, %u checks, private RX %u bytes, no hardware\n",
                checks, Link::kStorage);
}
