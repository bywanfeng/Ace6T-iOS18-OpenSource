// SPDX-License-Identifier: BSD-2-Clause-Patent
// Compile the staged PMIC worker and its observer unchanged on a host thread.
// Only the clock, PMIC link and read-only RAM window are synthetic.
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include "Adsp/QcomGlink.h"
#include "PlrMpssSchedule.hpp"
#include "PlrSmemPeers.hpp"
#include "PlrMpssOwner.hpp"

static constexpr unsigned kMillisecondScale = 1000000;
static constexpr uint64_t ticksPerMs = 24000, epoch = 8123456789012ull;
static uint64_t elapsedMs, polls, sends;
static void (*pollHook)();
static uint64_t mach_absolute_time() { return epoch + elapsedMs * ticksPerMs; }
static void absolutetime_to_nanoseconds(uint64_t t, uint64_t *ns) { *ns = (t * 125) / 3; }
static void clock_interval_to_deadline(unsigned ms, unsigned scale, uint64_t *deadline) {
    assert(scale == kMillisecondScale);
    *deadline = mach_absolute_time() + ms * ticksPerMs;
}
static void IOSleep(unsigned ms) {
    assert(ms == 20 || ms == 100);
    elapsedMs += ms;
}
using wait_result_t = int;
static std::vector<std::string> records;
static void IOLog(const char *format, ...) {
    char row[192];
    va_list args;
    va_start(args, format);
    const int n = vsnprintf(row, sizeof(row), format, args);
    va_end(args);
    assert(n > 0 && n < int(sizeof(row)));
    records.emplace_back(row);
}

#include "runtime.inc"
static unsigned plr59_owner_bytes() { return sizeof(plrmpss::Owner); }
static constexpr unsigned kSmemSize = plrmpss::smem::kBytes;
static uint32_t ram[kSmemSize / 4];
static constexpr unsigned partition = 0x10000;
static uint32_t &word(unsigned at) { assert(at < kSmemSize && !(at & 3)); return ram[at / 4]; }
static void setup() {
    constexpr unsigned table = plrmpss::smem::kTable, p = partition;
    word(table) = 0x434f5424; word(table + 4) = 1; word(table + 8) = 3;
    word(table + 32) = p; word(table + 36) = 4096; word(table + 44) = 1;
    word(p) = 0x54525024; word(p + 4) = 1; word(p + 8) = word(p + 16) = 4096;
    unsigned at = p + 32;
    for (unsigned id : {478, 479, 480}) {
        word(at) = (id << 16) | 0xa5a5;
        word(at + 4) = 32;
        at += 48;
    }
    word(p + 12) = 32 + 2 * 48;
    for (unsigned n = 1; n <= 2; ++n) {
        unsigned t = table + 32 + n * 48, b = p + 4096 * n;
        word(t) = b; word(t + 4) = 4096; word(t + 12) = n == 1 ? 2 : 13;
        word(b) = 0x54525024; word(b + 4) = word(t + 12);
        word(b + 8) = word(b + 16) = 4096;
        for (unsigned i = 0; i < 5; ++i) {
            const unsigned id = i < 3 ? 478 + i : n == 1 ? (i == 3 ? 429 : 443) : (i == 3 ? 616 : 617);
            word(b + 32 + 48 * i) = (id << 16) | 0xa5a5;
            word(b + 36 + 48 * i) = 32;
        }
        word(b + 12) = 32 + 48 * (n == 1 ? 5 : 2);
    }
}
struct PlrPmicSmemBus {
    struct { const uint8_t *bytes; } memory{reinterpret_cast<const uint8_t *>(ram)};
    int open(uint16_t peer) { assert(peer == 19); return 0; }
    int initGlink(QcomGlink &, unsigned client) { assert(client == 13); return 0; }
    void pollGlink(QcomGlink &g) {
        assert(++polls < 40000000);
        // PMIC remains closed until three minutes, then its replies time out.
        g.channel[0].up = elapsedMs >= 180000;
        // The synthetic peer publishes an RX descriptor after CommCenter's
        // R59 startup window. Nothing else writes this synthetic SMEM.
        if (elapsedMs >= 3500) word(partition + 8192 + 12) = 32 + 5 * 48;
        if (elapsedMs >= 121000) word(partition + 12) = 32 + 3 * 48;
        if (pollHook) pollHook();
        if (elapsedMs >= 604810000) g.broken = 1; // explicit test termination
    }
#include "observer.inc"
};
extern "C" QcomGlinkChannel *qcom_glink_channel(QcomGlink *g, const char *name,
    uint32_t, uint32_t, uint8_t *, const QcomGlinkClient *, void *, int) {
    assert(!strcmp(name, "PMIC_RTR_SOCCP_APPS"));
    return &g->channel[0];
}
extern "C" int qcom_glink_send(QcomGlink *g, QcomGlinkChannel *c, const void *, uint32_t n) {
    assert(c == &g->channel[0] && n == 24 && c->up);
    ++sends;
    return QcomGlinkOk;
}
#include "worker.inc"

// Only the host fixture supplies authentication receipts and inbound bytes.
// Insert a new generation in the long gap after the tenth scheduled sample.
static constexpr unsigned inbox = partition + 32 + 3*48 + 16;
static unsigned fixture_generation;
static void publishReady() {
    word(inbox-16) = (435u<<16)|0xa5a5;
    word(inbox-12) = 344;
    word(inbox-8) = 4;
    word(partition+12) = inbox-partition+344;
    word(inbox) = 0x504d5324;
    word(inbox+4) = 0x101;
    word(inbox+8) = 1;
    word(inbox+12) = 0x10010;
    word(inbox+16) = 0;
    word(inbox+20) = 0x76616c73;
    word(inbox+24) = 0x656b2d65;
    word(inbox+28) = 0x6c656e72;
    word(inbox+36) = 2;
    auto &r = plrmpss::runtime();
    struct TestReceipt {
        uint32_t fid=0x42000205, arginfo=1, calls=1, status=0;
        uint64_t args[4]={38}, x0=0, x1=0;
    } receipt;
    r.reset();
    fixture_generation = r.generation();
    assert(r.auth(fixture_generation,receipt,nowMs()));
    assert(!r.needsObservation());
    receipt.args[0] = 4;
    assert(r.auth(fixture_generation,receipt,nowMs()));
    assert(r.needsObservation() && !r.ready(nowMs()));
}

static void heartbeatHook() {
    auto &r=plrmpss::runtime();
    if (elapsedMs==55000) publishReady();
    if (elapsedMs>55000 && elapsedMs<=113000) {
        assert(r.generation()==fixture_generation && r.ready(nowMs()) && r.powered(nowMs()));
        if (elapsedMs==113000) word(inbox+36)=3; // fatal before next log deadline
    }
    if (elapsedMs>=114100) {
        assert(!r.needsObservation() && !r.ready(nowMs()) && !r.powered(nowMs()));
        assert(r.generation()!=fixture_generation);
        link.broken=1;
    }
}

static void heartbeatTest() {
    using namespace plrmpss;
    elapsedMs=0; polls=0; sends=0;
    setup();
    pollHook=heartbeatHook;
    std::thread thread(pmicPowerWorker,nullptr,0);
    thread.join();
    assert(elapsedMs==114100 && records.size()==1+3*11+1);
    assert(records[32].find("sample=10 elapsed_s=90 changed=0 auth=1 ready=1")!=std::string::npos);
    pollHook=nullptr;
    MpssSchedule schedule{};
    PlrPmicSmemBus bus;
    // Disarming the log at seven days must not disarm the owner's heartbeat.
    const auto n=records.size();
    publishReady();
    for (unsigned sec=0;sec<=20;++sec) {
        assert(bus.observeMpss(schedule,604801000ull+sec*1000)==1000);
        assert(pong_modem_is_ready() && runtime().generation()==fixture_generation);
        elapsedMs+=1000;
    }
    assert(records.size()==n);
    elapsedMs+=11000; // exactly twelve seconds since the last observation
    assert(!pong_modem_is_ready() && !pong_modem_is_powered());
    assert(bus.observeMpss(schedule,604833000ull)==0 && runtime().generation()!=fixture_generation);
    for (unsigned fault=0;fault<4;++fault) {
        publishReady();
        assert(bus.observeMpss(schedule,604840000ull)==1000 && pong_modem_is_ready());
        if (fault==0) word(inbox+16)=1;
        if (fault==1) word(inbox+36)=0;
        if (fault==2) word(inbox+36)=0x82;
        if (fault==3) word(inbox)=0;
        elapsedMs+=1000;
        assert(bus.observeMpss(schedule,604841000ull)==0 && !pong_modem_is_ready());
        assert(runtime().generation()!=fixture_generation && records.size()==n);
    }
    std::puts("PASS generated observer: late test auth, silent heartbeat, fatal, SSR, shutdown, invalid, stalled and expired generation");
}

int main() {
    setup();
    std::thread thread(pmicPowerWorker, nullptr, 0);
    thread.join();
    assert(elapsedMs >= 604810000 && sends > 100000 && link.broken && usbTrace[Error] == EIO);
    assert(records.size() == 1 + 3 * 63 + 1);
    assert(records.front().find(" auto_start=0\n") != std::string::npos);
    assert(records.back().find("ACE6T_USB: PMIC GLINK") == 0);
    std::vector<unsigned> at{0,1,2,3,4,14,24,34,44,54,90,120,150,180,300,900,1800,
                             3600,5400,7200,14400,21600,28800};
    for (unsigned hr = 12; hr <= 168; hr += 4) at.push_back(hr * 3600);
    for (unsigned i = 0; i < at.size(); ++i) {
        std::string meta = " sample=" + std::to_string(i);
        assert(records[1 + 3*i] == "PLR peers v1" + meta + " ref=0 adsp=0 aitems=31 wpss=0 witems=" +
               (at[i] < 4 ? "12" : "31") + "\n");
        if (i >= 10) meta += " elapsed_s=" + std::to_string(at[i]) +
                             " changed=" + (at[i] == 150 ? "1" : "0");
        assert(records[2 + 3*i] == (i < 10 ? "PLR radio v2" : "PLR radio v3") + meta +
               " auth=0 ready=0 port_errno=" + std::to_string(ENETDOWN) + "\n");
        assert(records[3 + 3*i] == (i < 10 ? "PLR MPSS v1" : "PLR MPSS v2") + meta +
               " result=6 items=" + (at[i] < 150 ? "12" : "28") + " state=0 restart=0\n");
    }
    std::printf("PASS staged PMIC host thread, %llu polls, %llu PMIC sends, 62 checkpoints + 1 change, explicit stop only\n",
                (unsigned long long)polls, (unsigned long long)sends);
    records.clear();
    link={};
    std::memset(ram,0,sizeof(ram));
    plrmpss::runtime()={};
    heartbeatTest();
}
