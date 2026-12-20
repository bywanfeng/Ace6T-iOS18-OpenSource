// SPDX-License-Identifier: BSD-2-Clause-Patent
// Exercise the exact generated thread loop. Only the SOCCP side, kernel clock,
// and external issuer are host fixtures. The modem side runs real GLINK.
extern "C" unsigned plr59_owner_bytes();
static Rig *pmicRig;
static constexpr unsigned kMillisecondScale=1000000, kSmemSize=smem::kBytes;
using wait_result_t=int;
static void clock_interval_to_deadline(unsigned ms,unsigned scale,uint64_t *to) {
    CHECK(scale==kMillisecondScale); *to=mach_absolute_time()+uint64_t(ms)*24000;
}
static void IOSleep(unsigned ms) { CHECK(ms==20 || ms==100); simulatedMs+=ms; }
static unsigned pmicPolls,radioLogs,mode;
static void IOLog(const char *format,...) {
    if (std::strstr(format,"auto_start=0")) ++radioLogs;
}
struct PlrPmicSmemBus {
    struct { const volatile uint8_t *bytes; } memory{pmicRig->h.base};
    int open(uint16_t host) { CHECK(host==19); return 0; }
    int initGlink(QcomGlink &,unsigned clientId) { CHECK(clientId==13); return 0; }
    void pollGlink(QcomGlink &g) {
        auto &r=*pmicRig;
        CHECK(++pmicPolls<2000);
        if (mode) {
            if (mode==2 && pmicPolls==2) CHECK(plr61_mpss_leave());
            if (pmicPolls==30) g.broken=1;
            return;
        }
        if (pmicPolls==1) CHECK(!r.job && !r.kicks && !pong_modem_is_ready());
        if (pmicPolls==3) {
            r.receipts();
            r.job=std::make_unique<UimWorker>(r.h,r.hooks);
            bool posted=false;
            std::thread producer([&]{posted=r.job->post();});
            producer.join(); CHECK(posted);
        }
        if (!r.job || r.job->phase()==P::Posted) return;
        r.remotePoll();
        if (r.hellos && !r.lookups) r.send(control(2));
        else if (r.lookups && r.job->phase()==P::Discovering) r.send(control(4));
        else if (r.slotRequests && !r.answers) {
            r.send(report(kCardStatus,cards({card(7)}),r.cardTx));
            r.send(report(kSlotStatus,onlyTwo,r.slotTx));
        }
        if (pmicPolls==960) {
            CHECK(r.answers==1 && r.result.mappedReady==2);
            CHECK(r.job->phase()==P::Watching && pong_modem_is_ready());
            r.restart()=1;
        }
        if (pmicPolls==961) {
            CHECK(r.job->phase()==P::StateLost && !pong_modem_is_ready());
            g.broken=1;
        }
    }
#include "observer.inc"
};
extern "C" QcomGlinkChannel *qcom_glink_channel(QcomGlink *g,const char *name,
    uint32_t,uint32_t,uint8_t *,const QcomGlinkClient *,void *,int) {
    CHECK(!std::strcmp(name,"PMIC_RTR_SOCCP_APPS")); return &g->channel[0];
}
extern "C" int qcom_glink_send(QcomGlink *,QcomGlinkChannel *,const void *,uint32_t) {
    std::abort(); // Deliberately no SOCCP application traffic in this fixture.
}
#include "worker.inc"
static void generated() {
    auto r=std::make_unique<Rig>();
    pmicRig=r.get();
    for (mode=1;mode<=2;++mode) {
        if (mode==1) CHECK(plr61_mpss_enter());
        std::thread blocked(pmicPowerWorker,nullptr,0);
        blocked.join();
        CHECK(pmicPolls==30 && radioLogs==(mode==1?0u:1u) && usbTrace[Error]==EIO && link.broken);
        if (mode==1) CHECK(plr61_mpss_leave());
        link={};
        pmicPolls=radioLogs=0;
    }
    mode=0;
    std::puts("PASS PMIC power kept polling through refused registration and lost MPSS consumer");
    std::thread thread(pmicPowerWorker,nullptr,0);
    thread.join();
    CHECK(pmicPolls==961 && radioLogs==1 && r->answers==1);
    CHECK(!UimWorker::availableGeneration() && !plr61_mpss_pump());
    std::puts("PASS generated PMIC observer + asynchronous post + 96 s heartbeat + two FIFOs + paired QMI + SSR");
}
