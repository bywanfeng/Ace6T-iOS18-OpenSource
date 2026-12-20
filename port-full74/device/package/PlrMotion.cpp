// SPDX-License-Identifier: BSD-2-Clause-Patent
// One ADSP worker owns GLINK, QRTR and the SEE clients. No sleeps or IOKit
// operations in the receive callbacks. The HID consumer has its own worker.
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include "QcomQrtr.h"
#include "PlrMotion.hpp"

namespace {
using namespace plrmotion;
constexpr unsigned sns = 0x190, clientBase = 0x4080;
constexpr unsigned packets = 16, intents = 8, maxRx = 4096;
struct Packet {uint8_t bytes[256]; uint32_t length;};
struct Stream {
    Uid uid;
    Sample latest;
    uint64_t retry;
    uint32_t count, attempts, empty, errors, ignored;
    uint16_t transaction;
    bool requested, configured, pending;
};
struct Router {
    QcomGlink *link;
    QcomGlinkChannel *channel;
    QcomQrtr qrtr;
    uint8_t storage[maxRx * intents], answer[224];
    Packet queue[packets];
    unsigned head, depth, node, port, locatorQueries, locatorReplies, malformed, sendErrors;
    uint64_t second, deadline, summary;
    uint16_t serial;
    bool expired, stalled;
    Stream streams[Count];
};
Router router;

// Only advertise domains listed by this board's adspr/adsps/adspua.jsn.
const char *const audio[] = {"avs/audio", nullptr};
const QcomPdDomain domains[] = {
    {"msm/adsp/root_pd", 74, nullptr}, {"msm/adsp/sensor_pd", 74, nullptr},
    {"msm/adsp/audio_pd", 74, audio}
};

int queuePacket(void *, const uint8_t *bytes, uint32_t length) {
    auto &r = router;
    if (r.depth == packets || length > sizeof(r.queue[0].bytes)) return -1;
    auto &p = r.queue[(r.head + r.depth) % packets];
    p.length = length;
    memcpy(p.bytes, bytes, length);
    ++r.depth;
    return 0;
}
void flush() {
    auto &r = router;
    for (unsigned i = 0; i < 4 && r.depth && r.channel->up; ++i) {
        const auto &p = r.queue[r.head];
        const int status = qcom_glink_send(r.link, r.channel, p.bytes, p.length);
        if (status == QcomGlinkAgain) break;
        if (status) ++r.sendErrors;
        --r.depth;
        r.head = (r.head + 1) % packets;
    }
}
void locator(void *, QcomQrtr *q, uint32_t port, uint32_t node, uint32_t remote,
             const uint8_t *data, uint32_t length) {
    ++router.locatorQueries;
    const auto n = qcom_servloc_answer(domains, 3, data, length, router.answer, sizeof(router.answer));
    if (n && !qcom_qrtr_send_data(q, port, node, remote, router.answer, n)) ++router.locatorReplies;
}

void reply(void *, QcomQrtr *, uint32_t port, uint32_t node, uint32_t remote,
           const uint8_t *data, uint32_t length) {
    auto &r = router;
    const unsigned i = port - clientBase;
    if (r.expired || i >= Count || !r.port || node != r.node || remote != r.port) return;
    auto &s = r.streams[i];
    if (!s.requested) return;
    QcomQmiMessage msg;
    if (qcom_qmi_parse(data, length, &msg) || msg.length != length - QCOM_QMI_HEADER) {
        ++r.malformed;
        return;
    }
    uint32_t n = 0;
    const auto *p = qcom_qmi_tlv(&msg, 2, &n);
    if (msg.type == QCOM_QMI_RESPONSE && msg.message == 0x20) {
        if (msg.transaction != s.transaction) return;
        if (!p || n != 4) ++r.malformed;
        else if (le(p, 4)) ++s.errors;
        return;
    }
    if (msg.type != QCOM_QMI_INDICATION || (msg.message != 0x21 && msg.message != 0x22)) return;
    if (!p || n < 2 || le(p, 2) != n - 2) {++r.malformed; return;}
    Uid resolved = s.uid;
    Sample sample = s.latest;
    switch (indication({p + 2, n - 2}, i, resolved, sample)) {
    case Invalid: ++r.malformed; break;
    case Ignored: ++s.ignored; break;
    case Unavailable:
    case Resolved:
        if (!resolved.valid()) ++s.empty;
        if (!(resolved == s.uid)) {
            s.uid = resolved;
            s.latest = {};
            s.retry = s.attempts = 0;
            s.pending = s.configured = false;
        }
        break;
    case Measurement:
        // Reject stale indications, uncertain calibration and out-of-order reports.
        if (!s.configured || !sample.accuracy) {++s.ignored; break;}
        s.latest = sample;
        s.pending = true;
        ++s.count;
        break;
    }
}
void resetEndpoint() {
    router.port = router.node = 0;
    for (auto &s : router.streams) s = {};
    router.head = router.depth = 0;
}
void state(void *, QcomGlinkChannel *, int up) {
    resetEndpoint();
    auto &q = router.qrtr;
    q.hello_sent = q.hello_received = 0;
    q.remote_count = 0;
    q.remote_node = QCOM_QRTR_NODE_BROADCAST;
    if (up) qcom_qrtr_start(&q);
}
void receive(void *, QcomGlinkChannel *, const uint8_t *data, uint32_t length) {
    if (length >= QCOM_QRTR_HEADER && le(data + 4, 4) == QCOM_QRTR_DATA &&
        le(data + 24, 4) != router.qrtr.local_node) {
        ++router.qrtr.rx_unrouted;
        return;
    }
    qcom_qrtr_receive(&router.qrtr, data, length);
}
void logStats(const char *phase) {
    const auto &r = router;
    const auto &q = r.qrtr;
    IOLog("PLR motion %s up=%u hello=%u remote=%u sns=%u:%u pd=%u/%u rx=%u bad=%u tx=%u refused=%u queued=%u malformed=%u\n",
          phase, unsigned(r.channel->up), unsigned(q.hello_received), q.remote_count,
          r.node, r.port, r.locatorReplies, r.locatorQueries, q.rx_packets, q.rx_bad, q.tx_packets,
          q.tx_refused + r.sendErrors, r.depth, r.malformed);
    for (unsigned i = 0; i < Count; ++i) {
        const auto &s = r.streams[i];
        IOLog("PLR motion %s suid=%u config_queued=%u tries=%u empty=%u errors=%u ignored=%u samples=%u\n",
              names[i], unsigned(s.uid.valid()), unsigned(s.configured), s.attempts, s.empty, s.errors,
              s.ignored, s.count);
        if (s.latest.ticks)
            IOLog("PLR motion %s accuracy=%u xyz=%d,%d,%d\n", names[i], unsigned(s.latest.accuracy),
                  s.latest.xyz[0], s.latest.xyz[1], s.latest.xyz[2]);
    }
}
void pump(uint64_t now) {
    auto &r = router;
    auto &q = r.qrtr;
    const int index = qcom_qrtr_find_remote(&q, sns);
    if (index < 0) {
        if (r.port) resetEndpoint();
        return;
    }
    const auto &remote = q.remote[index];
    if (!remote.port || remote.port == QCOM_QRTR_PORT_CTRL || remote.node == QCOM_QRTR_NODE_BROADCAST) return;
    if (r.port != remote.port || r.node != remote.node) {
        if (r.port) resetEndpoint();
        r.node = remote.node;
        r.port = remote.port;
        IOLog("PLR motion SNS service=400 instance=%#x node=%u port=%u\n", remote.instance, r.node, r.port);
    }
    for (unsigned i = 0; i < Count; ++i) {
        auto &s = r.streams[i];
        if (s.pending) {
            s.pending = false;
            r.deadline = now + 5 * r.second;
            plr_motion_submit(i, s.latest);
        }
        if (s.latest.ticks || s.attempts >= 3 || now < s.retry || r.depth >= packets / 2) continue;
        uint8_t packet[96];
        if (!++r.serial) ++r.serial;
        const auto n = request(packet, i, s.uid, r.serial);
        if (!n || qcom_qrtr_send_data(&q, clientBase + i, remote.node, remote.port, packet, n)) continue;
        s.transaction = r.serial;
        s.requested = true;
        s.configured = s.uid.valid();
        s.retry = now + 2 * r.second;
        if (!s.attempts++) IOLog("PLR motion %s request=%s tx=%u\n",
                                 names[i], s.configured ? "stream" : "lookup", unsigned(s.transaction));
    }
}
} // namespace

void plr_motion_open(QcomGlink *link) {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("plr-motion", &enabled, sizeof(enabled)) || enabled != 1) return;
    auto &r = router;
    r.link = link;
    nanoseconds_to_absolutetime(1000000000ULL, &r.second);
    qcom_qrtr_init(&r.qrtr, 1, queuePacket, nullptr);
    qcom_qrtr_add_service(&r.qrtr, QCOM_SERVLOC_SERVICE, QCOM_SERVLOC_INSTANCE, 1, locator, nullptr);
    for (unsigned i = 0; i < Count; ++i) {
        // The lookup service subscribes per client. Use a separate QRTR port for each.
        if (qcom_qrtr_add_service(&r.qrtr, 0, 0, clientBase + i, reply, nullptr)) return;
    }
    const QcomGlinkClient callbacks{state, receive};
    r.channel = qcom_glink_channel(link, "IPCRTR", maxRx, intents, r.storage, &callbacks, nullptr, 0);
    IOLog("PLR motion IPCRTR registered=%u\n", unsigned(r.channel != nullptr));
}
bool plr_motion_opened() {return router.channel != nullptr;}
bool plr_motion_poll(bool streams) {
    auto &r = router;
    if (!r.channel || r.link->broken) return false;
    if (r.channel->up && !r.qrtr.hello_sent) qcom_qrtr_start(&r.qrtr);
    flush();
    if (!streams || r.expired) return false;
    const uint64_t now = mach_absolute_time();
    if (!r.deadline) {
        r.deadline = now + 10 * r.second;
        r.summary = now + 2 * r.second;
    }
    if (r.channel->up) pump(now);
    if (now >= r.deadline) {
        // Only pump() consuming a new sample can renew the deadline.
        // A bound audio route may still need GLINK. Keep accepting fresh
        // sensor replies without republishing the previous measurement.
        if (!r.stalled) logStats("timeout");
        r.stalled = true;
        return false;
    }
    if (r.stalled) {
        r.stalled = false;
        logStats("recovered");
        r.summary = now + 30 * r.second;
    }
    if (now >= r.summary) {
        logStats("poll");
        r.summary = now + 30 * r.second;
    }
    return true;
}
void plr_motion_finish() {
    if (router.expired) return;
    if (!router.stalled || (router.link && router.link->broken)) logStats("link down");
    router.expired = true;
    plr_motion_stop_hid();
}
