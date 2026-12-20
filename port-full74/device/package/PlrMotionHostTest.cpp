// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-only two-ended, in-memory GLINK/QRTR test. Never linked into the board.
#if defined(KERNEL) || defined(NDEBUG)
#error Host assertions required
#endif
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include <random>
#include <algorithm>
#include "PlrMotion.hpp"
#if PLR_APPLE_PARSER
#include "IOHIDDescriptorParser.h"
#endif

namespace {
uint64_t clockNs;
bool enabled = true;
bool PE_parse_boot_argn(const char *key, unsigned *value, unsigned n) {
    assert(!strcmp(key, "plr-motion") && n == sizeof(*value));
    *value = enabled;
    return true;
}
uint64_t mach_absolute_time() {return clockNs;}
void nanoseconds_to_absolutetime(uint64_t ns, uint64_t *out) {*out = ns;}
}
#define IOLog std::printf
#include "PlrMotion.cpp"
#undef IOLog

namespace {
using namespace plrmotion;
using Bytes = std::vector<uint8_t>;
unsigned reports[Count]{}, stopped, requests[Count]{}, configured[Count]{}, located;
Sample submitted[Count]{};
constexpr uint32_t dspNode = 7, dspPort = 83;
QcomGlink ap{}, dsp{};
QcomGlinkChannel *dspChannel;
QcomQrtr server{};
uint32_t headA, headB, tailA, tailB;
uint8_t aToB[16384], bToA[16384], rxBuffer[8 * 1024];
void append(Bytes &dst, const Bytes &src) {dst.insert(dst.end(), src.begin(), src.end());}
void little(Bytes &dst, uint64_t v, unsigned n) {
    for (unsigned i = 0; i < n; ++i) dst.push_back(uint8_t(v >> (8 * i)));
}
void wrap(Bytes &dst, uint8_t tag, const Bytes &data) {
    assert(data.size() < 128);
    dst.push_back(tag);
    dst.push_back(uint8_t(data.size()));
    append(dst, data);
}
Uid address(unsigned i) {return {0xa0b0c0d000000000ULL + i, 11 + i};}
Bytes addrBytes(Uid id) {
    Bytes out{9}; little(out, id.low, 8); out.push_back(17); little(out, id.high, 8);
    return out;
}
Bytes event(uint32_t code, uint64_t timestamp, const Bytes &payload) {
    Bytes b{13}; little(b, code, 4); b.push_back(17); little(b, timestamp, 8);
    wrap(b, 26, payload);
    Bytes out; wrap(out, 18, b);
    return out;
}
Bytes source(Uid id) {Bytes out; wrap(out, 10, addrBytes(id)); return out;}
Bytes suid(unsigned i, bool empty = false) {
    Bytes p;
    const char *name = names[i];
    wrap(p, 10, Bytes(name, name + strlen(name)));
    if (!empty) wrap(p, 18, addrBytes(address(i)));
    Bytes out = source(lookup); append(out, event(768, 1, p)); return out;
}
uint32_t bits(float x) {uint32_t b; memcpy(&b, &x, sizeof(b)); return b;}
Bytes values(unsigned i, bool packed, unsigned accuracy = 3) {
    Bytes raw;
    for (float v : {i == Accel ? 9.80665f : i == Gyro ? 1.5707963f : 42.5f, -1.f, 0.f}) {
        if (!packed) raw.push_back(13);
        little(raw, bits(v), 4);
    }
    Bytes out;
    if (packed) wrap(out, 10, raw); else out = raw;
    append(out, {16, uint8_t(accuracy)});
    return out;
}
Bytes report(unsigned i, uint64_t ticks, unsigned accuracy = 3) {
    Bytes out = source(address(i));
    append(out, event(768, ticks, {13, 0, 0, 0, 0}));
    append(out, event(1025, ticks, values(i, i != Gyro, accuracy)));
    return out;
}
Bytes indicationBytes(const Bytes &body, bool jumbo = false) {
    Bytes b{4, 0, 0, uint8_t(jumbo ? 0x22 : 0x21), 0, 0, 0, 1, 8, 0};
    little(b, 11, 8);
    b.push_back(2); little(b, body.size() + 2, 2); little(b, body.size(), 2); append(b, body);
    b[5] = uint8_t(b.size() - 7);
    return b;
}
int emitDsp(void *, const uint8_t *p, uint32_t size) {
    return qcom_glink_send(&dsp, dspChannel, p, size);
}
void sendDsp(unsigned to, const Bytes &bytes, unsigned from = dspPort) {
    assert(!qcom_qrtr_send_data(&server, from, 1, to, bytes.data(), unsigned(bytes.size())));
}
void served(void *, QcomQrtr *, uint32_t, uint32_t node, uint32_t from, const uint8_t *data, uint32_t n) {
    assert(node == 1);
    QcomQmiMessage msg;
    assert(!qcom_qmi_parse(data, n, &msg));
    if (from == 1) {
        uint32_t bytes = 0;
        auto *list = qcom_qmi_tlv(&msg, 0x12, &bytes);
        assert(msg.message == 0x21 && msg.type == 2 && list && bytes && *list == 3);
        const char sensor[] = "msm/adsp/sensor_pd";
        assert(std::search(list, list + bytes, sensor, sensor + strlen(sensor)) != list + bytes);
        ++located;
        return;
    }
    const unsigned i = from - clientBase;
    assert(i < Count && msg.type == 0 && msg.message == 0x20 && msg.transaction);
    uint32_t len = 0;
    const uint8_t *p = qcom_qmi_tlv(&msg, 1, &len);
    assert(p && len >= 43 && le(p, 2) == len - 2);
    Bytes expected = source(requests[i] ? address(i) : lookup);
    expected.push_back(21);
    little(expected, requests[i] ? 513 : 512, 4);
    wrap(expected, 26, {8, 1, 16, 0});
    Bytes config;
    if (!requests[i]) {
        const char *name = names[i];
        wrap(config, 10, Bytes(name, name + strlen(name)));
        append(config, {16, 1, 24, 1});
        ++requests[i];
    } else {
        config.push_back(13); little(config, bits(i == Mag ? 25.f : 50.f), 4);
        ++configured[i];
    }
    Bytes body; wrap(body, 18, config); append(body, {24, 0}); wrap(expected, 34, body);
    assert(Bytes(p + 2, p + len) == expected);
    const auto payload = configured[i] ? report(i, 100) : suid(i);
    sendDsp(from, indicationBytes(payload, i == Mag));
}
void rxDsp(void *, QcomGlinkChannel *, const uint8_t *data, uint32_t n) {
    assert(!qcom_qrtr_receive(&server, data, n));
}
void exchange(unsigned rounds, bool stream) {
    while (rounds--) {
        assert(qcom_glink_poll(&dsp) >= 0 && qcom_glink_poll(&ap) >= 0);
        const bool live = plr_motion_poll(stream);
        assert(live == stream);
        clockNs += 5000000;
    }
}
void paired() {
    const QcomGlinkFifo a{&headA, &tailA, aToB, sizeof(aToB)}, b{&headB, &tailB, bToA, sizeof(bToA)};
    qcom_glink_init(&ap, a, b, nullptr, nullptr);
    qcom_glink_init(&dsp, b, a, nullptr, nullptr);
    enabled = false;
    plr_motion_open(&ap);
    assert(!plr_motion_opened());
    enabled = true;
    plr_motion_open(&ap);
    assert(plr_motion_opened());
    qcom_qrtr_init(&server, dspNode, emitDsp, nullptr);
    assert(!qcom_qrtr_add_service(&server, 400, 0x101, dspPort, served, nullptr));
    const QcomGlinkClient cb{nullptr, rxDsp};
    dspChannel = qcom_glink_channel(&dsp, "IPCRTR", 1024, 8, rxBuffer, &cb, nullptr, 1);
    assert(dspChannel);
    // The host exercises GLINK progress on a second channel. The generated
    // worker's grant and lifetime decisions are tested in motion-audio.rs.
    uint8_t apStorage[128]{}, dspStorage[128]{};
    unsigned audioRx = 0;
    const QcomGlinkClient companion{nullptr, [](void *context, QcomGlinkChannel *,
                                                const uint8_t *data, uint32_t n) {
        assert(context && n == 4 && !memcmp(data, "tick", 4));
        ++*static_cast<unsigned *>(context);
    }};
    auto *audioAp = qcom_glink_channel(&ap, "adsp_apps", 64, 2, apStorage, &companion, &audioRx, 0);
    auto *audioDsp = qcom_glink_channel(&dsp, "adsp_apps", 64, 2, dspStorage, &companion, nullptr, 1);
    assert(audioAp && audioDsp);
    exchange(20, false);
    assert(dspChannel->up && router.qrtr.hello_received && server.remote_count == 1);
    assert(server.remote[0].service == QCOM_SERVLOC_SERVICE);
    sendDsp(1, {0, 9, 0, 0x21, 0, 14, 0, 1, 11, 0, 't','m','s','/','s','e','r','v','r','e','g'});
    exchange(8, false);
    assert(located == 1 && !requests[0] && !requests[1] && !requests[2]);
    exchange(35, true);
    for (unsigned i = 0; i < Count; ++i) {
        assert(requests[i] == 1 && configured[i] == 1 && reports[i] == 1);
        assert(submitted[i].ticks == 100 && submitted[i].accuracy == 3);
        assert(submitted[i].xyz[0] == (i == Accel ? 1000 : i == Gyro ? 900 : 425));
        assert(submitted[i].xyz[1] == (i == Accel ? -102 : i == Gyro ? -573 : -10));
        assert(submitted[i].xyz[2] == 0);
    }
    sendDsp(clientBase, indicationBytes(report(Accel, 100)));        // duplicate
    sendDsp(clientBase, indicationBytes(report(Gyro, 101)));         // wrong SUID
    sendDsp(clientBase, indicationBytes(report(Accel, 102, 0)));     // unreliable
    sendDsp(clientBase, indicationBytes(report(Accel, 103)), 100);   // wrong port
    auto damaged = indicationBytes(report(Accel, 104)); damaged[21] ^= 1;
    sendDsp(clientBase, damaged);
    exchange(8, true);
    assert(reports[0] == 1 && router.malformed == 1);
    for (unsigned t = 105; t < 405; ++t) {
        sendDsp(clientBase, indicationBytes(report(Accel, t)));
        exchange(1, true);
    }
    assert(reports[0] == 301 && !ap.dropped && !dsp.dropped);
    clockNs += 5000000000;
    assert(!plr_motion_poll(true) && router.stalled && !router.expired && !stopped);
    assert(audioAp->up && audioDsp->up);
    assert(!qcom_glink_send(&dsp, audioDsp, "tick", 4));
    const auto deadline = router.deadline;
    sendDsp(clientBase, indicationBytes(report(Accel, 404)));    // duplicate
    sendDsp(clientBase, indicationBytes(report(Accel, 405, 0))); // unreliable
    sendDsp(clientBase, indicationBytes(report(Gyro, 406)));     // wrong sensor
    for (unsigned i = 0; i < 10; ++i) {
        assert(qcom_glink_poll(&dsp) >= 0 && qcom_glink_poll(&ap) >= 0);
        assert(!plr_motion_poll(true) && router.stalled && !router.expired && !stopped);
        clockNs += 5000000;
    }
    assert(audioRx == 1 && reports[Accel] == 301 && router.deadline == deadline);
    sendDsp(clientBase, indicationBytes(report(Accel, 407)));
    exchange(4, true);
    assert(!router.stalled && !router.expired && !stopped && router.deadline > deadline);
    assert(reports[Accel] == 302 && submitted[Accel].ticks == 407);
    assert(!ap.dropped && !dsp.dropped && audioAp->up && audioDsp->up);
    clockNs += 5000000000;
    assert(!plr_motion_poll(true) && router.stalled && !stopped);
    plr_motion_finish();
    plr_motion_finish();
    assert(router.expired && !plr_motion_poll(true) && stopped == 1);
    // An absent SSC cannot pin the DSP worker. A disabled client stays inert.
    router = {};
    qcom_glink_init(&ap, a, b, nullptr, nullptr);
    plr_motion_open(&ap);
    assert(plr_motion_poll(true));
    clockNs += 10000000000;
    assert(!plr_motion_poll(true) && router.stalled && stopped == 1 && !router.qrtr.rx_packets);
    plr_motion_finish();
    plr_motion_finish();
    assert(!plr_motion_poll(true) && router.expired && stopped == 2 && !router.qrtr.rx_packets);
    // A separate owner lifetime loses the GLINK before the initial timeout.
    router = {};
    qcom_glink_init(&ap, a, b, nullptr, nullptr);
    plr_motion_open(&ap);
    assert(plr_motion_poll(true));
    ap.broken = 1;
    assert(!plr_motion_poll(true) && !router.stalled);
    plr_motion_finish();
    plr_motion_finish();
    assert(router.expired && stopped == 3 && !router.qrtr.rx_packets);
    std::puts("PASS companion GLINK service during SEE timeout, fresh-only recovery and idempotent stop");
}
void protocolTests() {
    Uid uid{};
    Sample sample{};
    const auto body = suid(Mag);
    assert(indication({body.data(), unsigned(body.size())}, Accel, uid, sample) == Invalid);
    assert(indication({body.data(), unsigned(body.size())}, Mag, uid, sample) == Resolved);
    assert(uid == address(Mag));
    auto data = report(Mag, 200);
    append(data, event(1025, 201, values(Mag, false)));
    append(data, event(1025, 199, values(Mag, true)));
    assert(indication({data.data(), unsigned(data.size())}, Mag, uid, sample) == Measurement);
    assert(sample.ticks == 201);
    data.push_back(255);
    sample = {};
    assert(indication({data.data(), unsigned(data.size())}, Mag, uid, sample) == Invalid && !sample.ticks);
    data = report(Mag, 250);
    for (unsigned n = 0; n < data.size(); ++n)
        assert(indication({data.data(), n}, Mag, uid, sample) != Measurement && !sample.ticks);
    data = suid(Mag, true);
    assert(indication({data.data(), unsigned(data.size())}, Mag, uid, sample) == Unavailable);
    assert(!uid.valid());
    int16_t v;
    for (unsigned i = 0; i < Count; ++i) {
        assert(!scale(i, 0x7fc00000, v) && !scale(i, 0xff800000, v));
        assert(scale(i, 1, v) && v == 0);
    }
    assert(!scale(Accel, bits(9999.f), v));
    std::mt19937 rng(57);
    for (unsigned k = 0; k < 50000; ++k) {
        const unsigned i = k % Count;
        const float x = float(int(rng() % 200001) - 100000) / 1000;
        const long ref = std::lround(x * (i == Accel ? 1000.0 / 9.80665 : i == Gyro ? 572.9578 : 10.0));
        const bool valid = scale(i, bits(x), v);
        assert(valid == (std::abs(ref) <= 32767));
        if (valid) assert(v == ref);
        auto mutated = report(i, k + 1);
        for (unsigned e = 0; e < 3; ++e) mutated[rng() % mutated.size()] ^= uint8_t(rng());
        Uid addr = address(i);
        Sample out{};
        (void)indication({mutated.data(), unsigned(mutated.size())}, i, addr, out);
    }
}
#if PLR_APPLE_PARSER
void descriptors() {
    const unsigned primary[]{3, 9, 10}, sensor[]{0x73, 0x7a, 0x8b}, first[]{0x453, 0x457, 0x485};
    for (unsigned i = 0; i < Count; ++i) {
        auto d = hidDescriptor(i);
        HIDPreparsedDataRef ref = nullptr;
        assert(!HIDOpenReportDescriptor(d.bytes, sizeof(d.bytes), &ref, kHIDFlag_StrictErrorChecking));
        HIDCapabilities caps{};
        assert(!HIDGetCapabilities(ref, &caps));
        assert(caps.usagePage == 0xff00 && caps.usage == primary[i]);
        assert(caps.inputReportByteLength == 6 && caps.numberInputValueCaps == 3);
        HIDValueCapabilities axes[3]{};
        UInt32 n = 3;
        assert(!HIDGetValueCapabilities(kHIDInputReport, axes, &n, ref) && n == 3);
        for (auto &axis : axes) {
            assert(axis.collectionUsagePage == 0x20 && axis.collectionUsage == sensor[i]);
            assert(axis.physicalMin == -32767 && axis.physicalMax == 32767 && axis.bitSize == 16);
            assert((axis.unitExponent & 15) == (i == Accel ? 13 : 15));
            const auto j = axis.u.notRange.usage - first[i];
            assert(j < 3 && axis.startBit == int(j * 16));
        }
        assert(!HIDCloseReportDescriptor(ref));
    }
    std::puts("PASS Apple IOHIDDescriptorParser, 3 strict six-byte XYZ descriptors");
}
#endif
}

void plr_motion_submit(unsigned i, const plrmotion::Sample &sample) {
    assert(i < plrmotion::Count);
    submitted[i] = sample;
    ++reports[i];
}
void plr_motion_stop_hid() {++stopped;}
int main() {
    protocolTests();
    paired();
#if PLR_APPLE_PARSER
    descriptors();
#endif
    std::puts("PASS in-memory GLINK + QRTR + SERVLOC + SEE, 304 mock samples, 50000 vector conversions and mutations");
}
