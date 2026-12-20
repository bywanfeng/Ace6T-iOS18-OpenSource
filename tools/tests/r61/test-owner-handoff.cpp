// SPDX-License-Identifier: BSD-2-Clause-Patent
// Source-only regression. Use --local for actual PMIC, GLINK and QRTR paths.
#include "PlrModemRuntime.hpp"
#include "PlrMpssQmux.hpp"
#include "mpss-fixtures.hpp"

namespace plrmpss {
// This harness provides ONLY the Owner members used by the extracted methods.
// Standalone tests never construct a device, a FIFO or any storage.
struct Owner {
    Runtime *radio;
    unsigned boot,session;
    bool lost;
    struct {
        unsigned generation;
        bool up;
        bool online() const { return up; }
    } transport;
    uint64_t (*clock)(const void *);
    const void *clockContext;
    QueryState state;
#include "host-current.inc"
};
}

namespace {
using D=Qmux::Disposition;
struct Receipt {
    uint32_t fid=0x42000205, arginfo=1, calls=1, status=0;
    uint64_t args[4]={38}, x0=0, x1=0;
};
constexpr smem::Observation ready{smem::Valid,30,2,0};
constexpr uint64_t first=0x10000001full;
static uint64_t clockMs(const void *p) { return *static_cast<const uint64_t *>(p); }
static void authenticate(Runtime &rt,uint64_t now,smem::Observation sample) {
    Receipt r;
    const auto gen=rt.generation();
    CHECK(rt.auth(gen,r,now));
    r.args[0]=4;
    CHECK(rt.auth(gen,r,now));
    rt.observe(sample,now);
    CHECK(rt.ready(now));
}
enum class Mode { Healthy, LaterHeartbeat, Boundary, Expired, Backwards, SilentOwner,
    NoInbound, BadInbound, Fatal, NoReady, StopAck, ShutdownAck, Restart, NewBoot,
    NewQrtr, Offline, MissingClock, Lost };
static void run(Mode mode) {
    Runtime rt{};
    uint64_t now=first;
    rt.observe(ready,now);
    authenticate(rt,now,ready);
    Owner owner{&rt,rt.generation(),1,false,{1,true},clockMs,&now,{}};
    auto &q=owner.state;
    q.now=now; q.uim=online(); q.open=q.helloSent=true;
    q.guard=Owner::hostCurrent; q.guardContext=&owner;
    q.setExtra(2,{peer,service+2,1});
    Qmux mux{},another{};
    CHECK(owner.bindHost(mux));
    Qmux::Reply reply{};
    const auto host=[&](const Bytes &b) {return mux.submit(0,b.data(),b.size(),100,reply);};
    CHECK(host({1,15,0,0,0,0,0,7,0x22,0,4,0,1,1,0,11})==D::Control);
    const auto id=reply.bytes[23];
    CHECK(id && host({1,12,0,0,11,id,0,1,0,0x2f,0,0,0})==D::Queued);
    CHECK(expect(q.uim,kCardStatus,1,now,100));
    q.jobs[0].state=Outcome::Waiting;
    const auto event=rx(q.uim,report(kCardStatus,cards({card(7)}),1),now);
    CHECK(q.finishUim(0,event,false) && q.jobs[0].state==Outcome::Answer && q.uim.cards.ready==1);
    // The host has not taken the result. There is no intervening owner poll.
    switch (mode) {
    case Mode::Healthy: break;
    case Mode::LaterHeartbeat: now+=1000; rt.observe(ready,now); break;
    case Mode::Boundary: now+=11999; break;
    case Mode::Expired: now+=12000; break;
    case Mode::Backwards: --now; break;
    case Mode::SilentOwner:
        for (unsigned i=0;i<12;++i) { now+=1000; rt.observe(ready,now); }
        CHECK(rt.ready(now)); break;
    case Mode::NoInbound: rt.observe({smem::NoInbound,12,0,0},now); break;
    case Mode::BadInbound: rt.observe({smem::BadInbound,30,0,0},now); break;
    case Mode::Fatal: rt.observe({smem::Valid,30,3,0},now); break;
    case Mode::NoReady: rt.observe({smem::Valid,30,0,0},now); break;
    case Mode::StopAck: rt.observe({smem::Valid,30,10,0},now); break;
    case Mode::ShutdownAck: rt.observe({smem::Valid,30,130,0},now); break;
    case Mode::Restart: rt.observe({smem::Valid,30,2,1},now); break;
    case Mode::NewBoot:
        rt.observe({smem::Valid,30,2,1},now);
        authenticate(rt,now,{smem::Valid,30,2,1});
        CHECK(rt.generation()!=owner.boot && rt.ready(now)); break;
    case Mode::NewQrtr: ++owner.transport.generation; break;
    case Mode::Offline: owner.transport.up=false; break;
    case Mode::MissingClock: owner.clock=nullptr; break;
    case Mode::Lost: owner.lost=true; break;
    }
    const bool ok=mode==Mode::Healthy || mode==Mode::LaterHeartbeat || mode==Mode::Boundary;
    CHECK(owner.bindHost(another)==ok);
    CHECK(owner.request(Query::Device,200)==ok);
    Qmux::Completion completion{};
    completion.cards.ready=7; completion.transaction=55;
    CHECK(mux.take(Query::Card,completion)==ok);
    CHECK(completion.cards.ready==ok && completion.transaction==ok);
    CHECK(host({1,12,0,0,11,id,0,2,0,0x47,0,0,0})==(ok ? D::Queued : D::Offline));
    if (ok) CHECK(q.jobs[1].began==now && q.jobs[2].began==now);
    else CHECK(q.highWater==1 && q.jobs[1].state==Outcome::Empty && q.jobs[2].state==Outcome::Empty);
    CHECK(!mux.take(Query::Card,completion));
}
} // namespace
int main() {
    for (unsigned i=0;i<=unsigned(Mode::Lost);++i) run(Mode(i));
    std::printf("PASS owner handoff, 18 source-only cases, %u assertions\n",checks);
}
