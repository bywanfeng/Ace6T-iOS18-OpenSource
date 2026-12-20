// SPDX-License-Identifier: BSD-2-Clause-Patent
// All inputs are synthetic. The PMIC observer, UIM worker, owner, QRTR, SMEM
// reader and both GLINK peers execute their production code against host RAM.
#include "PlrMpssWorker.hpp"
#include "PlrMpssSchedule.hpp"
#include "PlrSmemPeers.hpp"
#include "mpss-fixtures.hpp"
#include "Adsp/QcomGlink.h"
#include <kern/clock.h>
#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <thread>
#include <utility>
using P = UimWorker::Phase;
using H = UimWorker::Handoff;
using Hooks = UimWorker::Hooks;
using detail::u16;
using detail::u32;
uint64_t simulatedMs = 0x10000001full;
static constexpr unsigned part=0x10000, partSize=0x7c000, fifo=16384;
static uint64_t ticket;
static uint16_t highest;
static unsigned cases;
struct Rig {
    alignas(8) uint32_t ram[smem::kBytes/4]{};
    PlrMpssGlink remote{};
    PlrMpssGlinkChannel *remoteChannel{};
    uint8_t storage[Link::kStorage]{};
    H h{};
    Hooks hooks{this,current,kick,answer};
    std::unique_ptr<UimWorker> job;
    unsigned kicks{}, answers{}, hellos{}, lookups{}, cardRequests{}, slotRequests{};
    uint16_t cardTx{}, slotTx{};
    UimWorker::Result result{};
    bool permitted=true, interrupt=false, reenter=false;
    unsigned movedCursor{};
    uint32_t &at(unsigned pos) {
        CHECK(!(pos&3) && pos<smem::kBytes);
        return ram[pos/4];
    }
    uint32_t &state() { return at(h.inbound+36); }
    uint32_t &restart() { return at(h.inbound+16); }
    uint32_t &index(unsigned n) { return at(h.descriptor+4*n); }
    static bool current(void *ctx,const H &offered) {
        auto &r=*static_cast<Rig *>(ctx);
        CHECK(offered.ticket==r.h.ticket);
        return r.permitted;
    }
    static void kick(void *ctx) {
        auto &r=*static_cast<Rig *>(ctx);
        ++r.kicks;
        if (r.reenter) {
            CHECK(!plr61_mpss_enter() && !plr61_mpss_pump() && !plr61_mpss_leave());
            CHECK(!r.job->post());
        }
        if (r.interrupt) r.restart()^=1;
        if (r.movedCursor) {
            auto &cursor=r.index(r.movedCursor);
            cursor=(cursor+8)%fifo;
            r.movedCursor=0;
        }
    }
    static void answer(void *ctx,const UimWorker::Result &out) {
        auto &r=*static_cast<Rig *>(ctx);
        CHECK(r.job && r.job->phase()==P::Querying && !r.job->released());
        CHECK(out.generation==r.h.generation && out.ticket==r.h.ticket);
        CHECK(out.completedMs>=out.startedMs && out.completedMs==simulatedMs);
        CHECK(out.completedMs-out.startedMs<r.h.queryMs && pong_modem_is_ready());
        CHECK(++r.answers==1 && r.cardRequests==1 && r.slotRequests==1);
        r.result=out;
    }
    static void capture(void *ctx,PlrMpssGlinkChannel *,const uint8_t *p,uint32_t n) {
        auto &r=*static_cast<Rig *>(ctx);
        CHECK(n>=36 && u32(p)==1 && u32(p+8)==ap);
        const auto type=u32(p+4);
        if (type==2 || type==10) {
            CHECK(u32(p+12)==kControl && u32(p+28)==kControl && u32(p+32)==type);
            if (type==2) CHECK(++r.hellos==1);
            else CHECK(++r.lookups==1);
            return;
        }
        // Only two read-only UIM requests can reach the remote. QRTR carries
        // a seven-byte QMI SDU, not the original local QMUX frame.
        CHECK(type==1 && n==40 && u32(p+20)==7 && !p[32] && !u16(p+37));
        CHECK(u32(p+12)==client && u32(p+24)==peer && u32(p+28)==service);
        const uint16_t tx=u16(p+33), msg=u16(p+35);
        CHECK(tx>highest);
        highest=tx;
        if (msg==kCardStatus) {
            CHECK(++r.cardRequests==1 && !r.slotRequests);
            r.cardTx=tx;
        } else {
            CHECK(msg==kSlotStatus && ++r.slotRequests==1 && r.cardRequests==1);
            r.slotTx=tx;
        }
    }
    Rig() {
        ++cases;
        simulatedMs+=30000;
        h.ticket=++ticket;
        h.expiresMs=simulatedMs+300000;
        h.localNode=ap; h.peerNode=peer;
        h.discoveryMs=6000; h.queryMs=2000;
        h.base=reinterpret_cast<volatile uint8_t *>(ram);
        h.bytes=sizeof ram; h.partition=part;
        h.coherent=h.drained=h.routeVerified=h.exclusive=true;
        const auto toc=smem::kTable;
        at(toc)=0x434f5424; at(toc+4)=at(toc+8)=1;
        at(toc+32)=part; at(toc+36)=partSize; at(toc+44)=1;
        at(part)=0x54525024; at(part+4)=1; at(part+8)=at(part+16)=partSize;
        unsigned off=part+32;
        auto item=[&](unsigned id,unsigned n,unsigned pad) {
            at(off)=(id<<16)|0xa5a5;
            at(off+4)=n; at(off+8)=pad;
            off+=16+n;
            return off-n;
        };
        h.inbound=item(435,344,4); h.descriptor=item(478,32,0);
        h.tx=item(479,fifo,0); h.rx=item(480,fifo,0);
        at(part+12)=off-part;
        const auto in=h.inbound;
        at(in)=0x504d5324; at(in+4)=0x101; at(in+8)=1; at(in+12)=0x10010;
        at(in+20)=0x76616c73; at(in+24)=0x656b2d65; at(in+28)=0x6c656e72;
        state()=2;
        // Only the synthetic peer initializes its local indices in test RAM.
        plr_mpss_glink_init(&remote,{&index(3),&index(2),h.base+h.rx,fifo},
                           {&index(1),&index(0),h.base+h.tx,fifo},nullptr,nullptr);
        for (unsigned i=0; i<4; ++i) index(i)=fifo-8;
        const PlrMpssGlinkClient cb{nullptr,capture};
        remoteChannel=plr_mpss_glink_channel(&remote,"IPCRTR",17408,10,storage,&cb,this,0);
        CHECK(remoteChannel);
    }
    void receipts() {
        h.generation=UimWorker::availableGeneration();
        CHECK(h.generation);
        h.dtb.generation=h.generation; h.dtb.ticket=h.ticket; h.dtb.ms=simulatedMs-1;
        auto &r=h.dtb.result;
        r.fid=SM8750_SCM_PAS_AUTH_AND_RESET; r.arginfo=1; r.calls=1; r.args[0]=0x26;
        h.modem=h.dtb; h.modem.result.args[0]=4; h.modem.ms=simulatedMs;
    }
    void begin() {
        CHECK(!UimWorker::availableGeneration() && !plr61_mpss_pump());
        CHECK(plr61_mpss_enter() && !plr61_mpss_enter());
        const auto o=smem::snapshot(h.base,h.bytes);
        CHECK(o.result==smem::Valid && o.items==30);
        sampleRuntime(o);
        CHECK(plr61_mpss_pump() && !pong_modem_is_ready());
        receipts();
    }
    void post() {
        job=std::make_unique<UimWorker>(h,hooks);
        CHECK(job->post() && job->phase()==P::Posted && !job->post());
    }
    void remotePoll() { CHECK(plr_mpss_glink_poll(&remote)>=0); }
    void step(unsigned advance=1) {
        simulatedMs+=advance;
        CHECK(plr61_mpss_pump());
        remotePoll();
    }
    void send(const Bytes &data) {
        CHECK(!plr_mpss_glink_send(&remote,remoteChannel,data.data(),uint32_t(data.size())));
    }
    void hello() {
        begin();
        post();
        ++simulatedMs;
        CHECK(plr61_mpss_pump());
        CHECK(job->phase()==P::Discovering && pong_modem_is_ready());
        CHECK(index(0)==fifo-8 && !index(1) && index(2)==fifo-8 && index(3)==fifo-8);
        CHECK(h.base[h.tx+fifo-6]==1); // VERSION written at retained tail, with wrap
        remotePoll();
        for (unsigned n=0;n<20 && !hellos;++n) step();
        CHECK(hellos==1 && !lookups && !cardRequests);
        send(control(2)); step();
        CHECK(lookups==1 && !answers);
    }
    void discover() {
        hello();
        send(control(4)); step();
        CHECK(job->phase()==P::Querying && !cardRequests && !answers);
    }
    void query() {
        discover(); step();
        CHECK(cardRequests==1 && slotRequests==1 && slotTx==cardTx+1 && !answers);
    }
    void expect(P phase) {
        CHECK(job->phase()==phase && job->released());
        CHECK(!pong_modem_is_ready() && !pong_modem_is_powered());
        auto before=kicks;
        CHECK(plr61_mpss_pump() && plr61_mpss_leave() && !plr61_mpss_pump());
        CHECK(kicks==before && !job->post() && !UimWorker::availableGeneration());
    }
    void pair(const Bytes &cardValue,const Bytes &slotValue,unsigned mapped) {
        send(report(kSlotStatus,slotValue,slotTx)); step();
        CHECK(!answers);
        send(report(kCardStatus,cardValue,cardTx)); step();
        CHECK(answers==1 && result.mappedReady==mapped && job->phase()==P::Watching);
        for (unsigned i=0;i<3;++i) step();
        CHECK(answers==1);
    }
};
static const Bytes absent{2,1,0,0,0,0,0,0,0,0xff,0,1,0,0,0,0,0,0,0,0xff,0};
static const Bytes both{2,2,0,0,0,1,0,0,0,1,0,2,0,0,0,1,0,0,0,2,0};
template<class Change>
static void reject(Change change,P expected=P::Rejected) {
    auto r=std::make_unique<Rig>();
    r->begin(); change(*r);
    const auto before=std::make_unique<std::array<uint32_t, smem::kBytes/4>>();
    std::memcpy(before->data(),r->ram,sizeof r->ram);
    r->post(); CHECK(plr61_mpss_pump());
    r->expect(expected);
    CHECK(!r->answers && !r->kicks && !std::memcmp(before->data(),r->ram,sizeof r->ram));
}
static void refusals() {
    reject([](Rig &r){r.h.exclusive=false;});
    reject([](Rig &r){r.h.drained=false;});
    reject([](Rig &r){r.h.coherent=false;});
    reject([](Rig &r){r.h.routeVerified=false;});
    reject([](Rig &r){r.h.localNode=r.h.peerNode;});
    reject([](Rig &r){r.h.localNode=kBroadcast;});
    reject([](Rig &r){r.h.peerNode=kControl;});
    reject([](Rig &r){r.h.discoveryMs=0;});
    reject([](Rig &r){r.h.queryMs=30001;});
    reject([](Rig &r){r.h.dtb.ticket=0;});
    reject([](Rig &r){++r.h.modem.generation;});
    reject([](Rig &r){--r.h.modem.ms; --r.h.modem.ms;});
    reject([](Rig &r){++r.h.modem.ms;});
    reject([](Rig &r){r.h.dtb.ms=simulatedMs-12000;});
    reject([](Rig &r){r.h.modem.result.x1=7;});
    reject([](Rig &r){r.h.dtb.result.x0=1;});
    reject([](Rig &r){r.h.dtb.result.calls=0;});
    reject([](Rig &r){std::swap(r.h.modem.result,r.h.dtb.result);});
    reject([](Rig &r){r.h.modem.result.fid=0;});
    reject([](Rig &r){r.h.bytes-=4;});
    reject([](Rig &r){r.h.base=nullptr;});
    reject([](Rig &r){r.h.base=reinterpret_cast<volatile uint8_t *>(UINTPTR_MAX-7);});
    reject([](Rig &r){r.hooks.kick=nullptr;});
    reject([](Rig &r){r.hooks.answer=nullptr;});
    reject([](Rig &r){r.hooks.current=nullptr;});
    reject([](Rig &r){r.h.expiresMs=simulatedMs;},P::LeaseLost);
    reject([](Rig &r){r.permitted=false; r.h.base=reinterpret_cast<volatile uint8_t *>(8);},P::LeaseLost);
    reject([](Rig &r){++r.h.generation; r.h.modem.generation=r.h.dtb.generation=r.h.generation;},P::StateLost);
    reject([](Rig &r){r.h.inbound+=8;},P::StateLost);
    reject([](Rig &r){r.h.descriptor=UINT32_MAX;},P::StateLost);
    reject([](Rig &r){r.h.tx=r.h.rx;},P::StateLost);
    reject([](Rig &r){r.h.rx+=8;},P::StateLost);
    reject([](Rig &r){r.at(r.h.rx-8)=4;},P::StateLost);
    reject([](Rig &r){r.at(part+16)-=16;},P::StateLost);
    reject([](Rig &r){r.at(r.h.rx-16)=0;},P::StateLost);
    reject([](Rig &r){r.at(smem::kTable+8)=2; r.at(smem::kTable+80)=part+256;
                       r.at(smem::kTable+84)=4096;},P::StateLost);
    reject([](Rig &r){r.at(r.h.inbound)=0;},P::StateLost);
    reject([](Rig &r){r.state()=3;},P::StateLost);
    reject([](Rig &r){r.state()=0;},P::StateLost);
    reject([](Rig &r){r.restart()=1;},P::StateLost);
    for (unsigned n=0;n<4;++n) {
        reject([n](Rig &r){r.index(n)=fifo;},P::StateLost);
        reject([n](Rig &r){r.index(n)=1;},P::StateLost);
        reject([n](Rig &r){r.index(n)=0;},P::StateLost);
    }
    std::printf("PASS %u denied offers without any FIFO or SMEM writes\n",cases);
}
static void sessions() {
    auto r=std::make_unique<Rig>();
    r->reenter=true;
    r->query();
    const auto previous=r->cardTx;
    r->pair(cards({card(7)}),onlyTwo,2);
    CHECK(r->result.cards.ready==1 && r->result.slots.present==2);
    for(unsigned i=0;i<90;++i) r->step(1000);
    CHECK(pong_modem_is_ready() && r->answers==1);
    auto oldTicket=r->h.ticket;
    r->restart()=1; r->step(); r->expect(P::StateLost);
    reject([oldTicket](Rig &a){a.h.modem.ticket=a.h.dtb.ticket=a.h.ticket=oldTicket;});
    r=std::make_unique<Rig>(); r->query();
    CHECK(r->cardTx>previous);
    r->send(report(kCardStatus,cards({card(7)}),previous)); r->step();
    r->send(report(kCardStatus,{0},r->cardTx)); r->step();
    r->pair(cards({emptyCard}),absent,0);
    CHECK(r->result.cards.absent==1 && r->result.slots.absent==3);
    r->job->cancel(); r->step(); r->expect(P::Cancelled);
    r=std::make_unique<Rig>(); r->query();
    r->pair(cards({card(2,2,1)}),onlyTwo,0);
    CHECK(r->result.cards.pin==1 && !r->result.cards.ready);
    r->send(control(5)); r->step(); r->expect(P::RouteLost);
    r=std::make_unique<Rig>(); r->query();
    r->pair(cards({card(7),card(7)}),both,3);
    r->send(control(3)); r->step(); r->expect(P::LinkLost);
    std::puts("PASS paired QMUX UIM: slot 2, absent, PIN, dual, reordered, stale/malformed, 90 s, BYE");
}
template<class Change>
static void interrupted(Change change,P expected,unsigned delta=1) {
    auto r=std::make_unique<Rig>(); r->query();
    r->send(report(kCardStatus,cards({card(7)}),r->cardTx)); r->step();
    CHECK(!r->answers);
    r->send(report(kSlotStatus,onlyTwo,r->slotTx));
    change(*r);
    const auto sent=r->kicks;
    const auto tail=r->index(2);
    simulatedMs+=delta;
    CHECK(plr61_mpss_pump());
    CHECK(r->kicks==sent && r->index(2)==tail && !r->answers);
    r->expect(expected);
}
static void faults() {
    // Both requests are queued. RX precedes TX in the next Owner poll.
    for (const auto &notification : {report(0x32,cards({emptyCard})),report(0x48,absent)}) {
        auto r=std::make_unique<Rig>(); r->discover();
        r->send(notification); r->step();
        CHECK(!r->cardRequests && !r->slotRequests && !r->answers);
        r->expect(P::RouteLost);
    }
    // The first VERSION wraps TX head to zero. An aligned foreign change
    // at the doorbell must not be adopted as the post-poll baseline.
    for (unsigned cursor : {1u,2u}) {
        auto r=std::make_unique<Rig>(); r->begin(); r->post();
        r->movedCursor=cursor;
        ++simulatedMs;
        CHECK(plr61_mpss_pump() && r->kicks==1 && !r->answers);
        CHECK(r->index(cursor)==(cursor==1 ? 8u : 0u));
        r->expect(P::LinkLost);
    }
    interrupted([](Rig &r){r.restart()=1;},P::StateLost);
    for (unsigned bits : {0u,3u,10u,130u})
        interrupted([bits](Rig &r){r.state()=bits;},P::StateLost);
    interrupted([](Rig &r){r.at(part+12)=32;},P::StateLost);
    interrupted([](Rig &r){r.index(1)=7;},P::StateLost);
    interrupted([](Rig &r){r.index(1)^=8;},P::StateLost);
    interrupted([](Rig &r){r.index(2)^=8;},P::StateLost);
    interrupted([](Rig &r){r.at(r.h.rx-8)=4;},P::StateLost);
    interrupted([](Rig &r){r.permitted=false;},P::LeaseLost);
    interrupted([](Rig &){simulatedMs-=5;},P::ClockLost);
    interrupted([](Rig &){},P::ClockLost,12000);
    interrupted([](Rig &){},P::QueryTimeout,2000);
    interrupted([](Rig &r){r.job->cancel();},P::Cancelled);
    interrupted([](Rig &){runtime().reset();},P::StateLost);
    auto r=std::make_unique<Rig>(); r->hello(); r->step(6000);
    r->expect(P::DiscoveryTimeout);
    r=std::make_unique<Rig>(); r->query();
    r->send(qmi(2,r->cardTx,kCardStatus,failure));
    r->step(); r->expect(P::QueryFailed);
    r=std::make_unique<Rig>(); r->query();
    r->send(report(kCardStatus,cards({card(7)}),r->cardTx)); r->step();
    r->send(report(kSlotStatus,absent,r->slotTx)); r->step();
    CHECK(!r->answers); r->expect(P::RouteLost);
    r=std::make_unique<Rig>(); r->query();
    r->send(report(0x48,absent)); r->step(); r->expect(P::RouteLost);
    r=std::make_unique<Rig>(); r->discover();
    r->interrupt=true;
    r->step();
    CHECK(r->cardRequests==1 && !r->slotRequests && !r->answers);
    r->expect(P::LinkLost);
    std::puts("PASS timeout, SSR, hotplug, mid-send SSR, lease and clock guards");
}
static void dispatch() {
    auto r=std::make_unique<Rig>();
    auto idle=std::make_unique<UimWorker>(r->h,r->hooks);
    CHECK(!idle->post());
    r->begin();
    r->post();
    auto second=std::make_unique<UimWorker>(r->h,r->hooks);
    bool wrong=false;
    std::thread other([&]{wrong=plr61_mpss_enter() || plr61_mpss_pump() || plr61_mpss_leave() ||
                             second->post();});
    other.join();
    CHECK(!wrong && !r->kicks);
    CHECK(plr61_mpss_leave() && r->job->phase()==P::ConsumerGone && !r->kicks);
    CHECK(!r->job->post() && !second->post());
    std::puts("PASS inactive mailbox, foreign thread, contention, post-before-exit");
}

#include "test-owner-worker-pmic.inc"

int main() {
    refusals();
    sessions();
    faults();
    dispatch();
    generated();
    std::printf("PASS %u RAM cases, %u checks, Worker=%zu B, no hardware verdict\n",cases,checks,sizeof(UimWorker));
}
