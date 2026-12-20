// SPDX-License-Identifier: BSD-2-Clause-Patent
// RAM-only. Real generated PMIC observer body, runtime, MPSS worker C ABI and Pong.
#include "PlrMpssOwner.hpp"
#include "Sm8750Scm.h"
#include "PlrMpssSchedule.hpp"
#include "PlrSmemPeers.hpp"
#include "mpss-fixtures.hpp"
#include <string>
#include <cstdlib>
#include <kern/clock.h>
using namespace plrmpss;
extern "C" {
bool plr59_attach(Owner*,PlrMpssGlink*,uint32_t,uint32_t,uint64_t,plrrmtfs::QmiServer*,bool);
bool plr59_mpss_auth(unsigned,const Sm8750SmcResult*,uint64_t);
bool plr59_poll(Owner*,uint64_t);
bool plr59_request(Owner*,unsigned,uint32_t);
void plr59_stop(Owner*);
unsigned plr59_owner_bytes();
bool plr59_qmux_bind(Owner*,Qmux*);
unsigned plr59_qmux_submit(Qmux*,unsigned,const uint8_t*,size_t,uint32_t,Qmux::Reply*);
bool plr59_qmux_take(Qmux*,unsigned,Qmux::Completion*);
}
uint64_t simulatedMs{};
static constexpr unsigned kSmemSize=smem::kBytes,p=0x10000,head=p+32+48*3,in=head+16;
static uint32_t ram[kSmemSize/4]{};
static uint32_t &word(unsigned offset) { CHECK(offset<kSmemSize && !(offset&3));return ram[offset/4]; }
static void init() {
    const auto t=smem::kTable;
    word(t)=0x434f5424; word(t+4)=word(t+8)=1;
    word(t+32)=p; word(t+36)=4096; word(t+44)=1;
    word(p)=0x54525024; word(p+4)=1; word(p+8)=word(p+16)=4096;
    for(unsigned k=0;k<3;++k) {
        word(p+32+48*k)=((478u+k)<<16)|0xa5a5; word(p+36+48*k)=32;
    }
    word(head)=(435u<<16)|0xa5a5; word(head+4)=344; word(head+8)=4; word(p+12)=head-p+360;
    word(in)=0x504d5324; word(in+4)=0x101; word(in+8)=1; word(in+12)=0x10010;
    word(in+20)=0x76616c73; word(in+24)=0x656b2d65; word(in+28)=0x6c656e72; word(in+36)=2;
}
static void IOLog(const char *,...) {}
struct Bus {
    struct { const uint8_t *bytes; } memory{reinterpret_cast<const uint8_t *>(ram)};
#include "observer.inc"
};
static Bus bus;
static MpssSchedule schedule{};
static void observe() {
    static const auto origin=simulatedMs;
    bus.observeMpss(schedule,simulatedMs-origin);
}
#include <deque>
using detail::u16;
using detail::u32;
using D=Qmux::Disposition;
static constexpr uint32_t dms=service+2;
struct Ring {
    uint32_t head,tail;
    uint8_t bytes[16384];
    PlrMpssGlinkFifo fifo() {return {&head,&tail,bytes,sizeof bytes};}
};
struct Rig {
    Ring a,b;
    Runtime &runtime=plrmpss::runtime();
    Owner owner;
    PlrMpssGlink local,remote;
    uint8_t pool[Link::kStorage];
    PlrMpssGlinkChannel *other;
    uint64_t &now=simulatedMs;
    std::deque<Bytes> sent;
    Qmux mux;
    Qmux::Reply reply;
    Qmux::Completion result;
    static void capture(void *ctx,PlrMpssGlinkChannel *,const uint8_t *data,uint32_t n) {
        static_cast<Rig *>(ctx)->sent.emplace_back(data,data+n);
    }
    void step() {
        CHECK(plr59_poll(&owner,++now));
        CHECK(plr_mpss_glink_poll(&remote)>=0);
    }
    void inject(const Bytes &p) {
        CHECK(plr_mpss_glink_send(&remote,other,p.data(),uint32_t(p.size()))==0);
        step();
    }
    Bytes take(uint32_t type) {
        for (unsigned i=0;i<10 && sent.empty();++i) step();
        CHECK(!sent.empty());
        auto f=sent.front();sent.pop_front();
        CHECK(u32(f.data()+4)==type && u32(f.data()+8)==ap);
        return f;
    }
    void setup() {
        now=0x10000001full;

        plr_mpss_glink_init(&local,a.fifo(),b.fifo(),nullptr,nullptr);
        plr_mpss_glink_init(&remote,b.fifo(),a.fifo(),nullptr,nullptr);
        observe();
        CHECK(!plr59_attach(&owner,&local,ap,peer,now,nullptr,true));
        Sm8750SmcResult r{}; r.fid=0x42000205; r.arginfo=r.calls=1; r.args[0]=38;
        const auto gen=runtime.generation();
        CHECK(plr59_mpss_auth(gen,&r,now));
        r.args[0]=4;CHECK(plr59_mpss_auth(gen,&r,now));
        CHECK(!plr59_attach(&owner,&local,ap,peer,now,nullptr,false) && !a.head && !b.head);
        CHECK(plr59_attach(&owner,&local,ap,peer,now,nullptr,true));
        const PlrMpssGlinkClient callbacks{nullptr,capture};
        other=plr_mpss_glink_channel(&remote,"IPCRTR",17408,10,pool,&callbacks,this,0);
        CHECK(other);
        for (unsigned i=0;i<16;++i) step();
        take(2);
        CHECK(!owner.request(Query::Card,10) && !plr59_qmux_bind(&owner,&mux));
        inject(control(2));take(10);
        inject(control(4));
        inject(control(4,2,1,dms));
        CHECK(!owner.request(Query::Device,100) && !plr59_qmux_bind(&owner,&mux));
        observe();
        step();
        CHECK(plr59_qmux_bind(&owner,&mux));
        CHECK(sent.empty());
    }
    D host(const Bytes &q,unsigned channel=0) {
        return D(plr59_qmux_submit(&mux,channel,q.data(),q.size(),100,&reply));
    }
    uint8_t alloc(uint8_t svc) {
        CHECK(host({1,15,0,0,0,0,0,7,0x22,0,4,0,1,1,0,svc})==D::Control);
        CHECK(reply.length==24 && reply.bytes[22]==svc && reply.bytes[23]);
        return reply.bytes[23];
    }
    Bytes query(uint8_t svc,uint8_t cid,uint8_t msg,uint8_t tx) {
        return {1,12,0,0,svc,cid,0,tx,0, msg,0,0,0};
    }
    void checkQuery(uint32_t from,uint32_t to,unsigned msg,unsigned tx) {
        auto p=take(1);
        CHECK(u32(p.data()+12)==from && u32(p.data()+24)==peer && u32(p.data()+28)==to);
        CHECK(u32(p.data()+20)==7 && !p[32] && u16(p.data()+33)==tx && u16(p.data()+35)==msg);
    }
};


int main(int argc,char **argv) {
    CHECK(argc==3);
    const std::string mode=argv[1];
    const bool fixed=std::atoi(argv[2])!=0;
    init();
    const auto x=smem::snapshot(bus.memory.bytes,kSmemSize);
    CHECK(x.result==smem::Valid && x.items==30 && x.state==2 && !x.restart);
    static Rig r{};
    if (mode=="attach-expired" || mode=="attach-future") {
        r.now=0x10000001full;
        plr_mpss_glink_init(&r.local,r.a.fifo(),r.b.fifo(),nullptr,nullptr);
        observe();
        Sm8750SmcResult receipt{};
        receipt.fid=0x42000205; receipt.arginfo=receipt.calls=1; receipt.args[0]=0x26;
        const auto boot=r.runtime.generation();
        CHECK(plr59_mpss_auth(boot,&receipt,r.now));
        receipt.args[0]=4;
        CHECK(plr59_mpss_auth(boot,&receipt,r.now));
        observe();
        CHECK(pong_modem_is_ready());
        auto supplied=r.now;
        if (mode=="attach-future") ++supplied;
        else r.now+=12000;
        const bool ok=plr59_attach(&r.owner,&r.local,ap,peer,supplied,nullptr,true);
        printf("case=%-13s attach=%d tx=%d\n",mode.c_str(),ok,r.a.head!=0);
        CHECK(ok==!fixed && !r.a.head);
        if (!ok) CHECK(r.local.next_lcid==1);
        plr59_stop(&r.owner);
        return 0;
    }
    r.setup();
    CHECK(plr59_owner_bytes()==sizeof(Owner));
    const auto cid=r.alloc(11);
    CHECK(r.host(r.query(11,cid,0x2f,30))==D::Queued);
    r.step(); r.checkQuery(client,service,0x2f,1);
    r.inject(report(kCardStatus,cards({card(7)}),1));
    CHECK(r.owner.observations().uim.cards.ready==1 && r.sent.empty());
    const auto gen=r.runtime.generation();
    const auto sentBefore=r.a.head;
    observe(); // ensure the first expiry boundary coincides with last Owner poll
    const auto then=r.now;
    if (mode=="old-poll" || mode=="new-queue" || mode=="poll-stall") {
        if (mode=="new-queue") { r.now+=1000; observe(); }
        CHECK(r.host(r.query(11,cid,0x47,31))==D::Queued);
        const auto &q=r.owner.observations().jobs[1];
        const int elapsed=int(r.now-q.began);
        if (mode=="old-poll") r.now+=12000;
        if (mode=="poll-stall") for(unsigned i=0;i<12;++i){r.now+=1000;observe();}
        const bool active=plr59_poll(&r.owner,mode=="old-poll"?then:r.now);
        printf("case=%-13s queueAge=%d poll=%d waiting=%d timeout=%d\n",
            mode.c_str(),elapsed,active,q.state==Outcome::Waiting,q.state==Outcome::Timeout);
        if (mode=="new-queue") {
            CHECK(active && elapsed==(fixed?0:1000));
            CHECK(q.state==(fixed?Outcome::Waiting:Outcome::Timeout));
        } else {
            CHECK(active!=fixed);
            if (fixed) CHECK(!r.owner.observations().open && r.a.head==sentBefore &&
                             !plr59_poll(&r.owner,r.now));
            if (!fixed && mode=="old-poll") CHECK(q.state==Outcome::Waiting);
        }
        plr59_stop(&r.owner);
        return 0;
    }
    if (mode=="fatal") {word(in+36)=3;observe();}
    else if (mode=="restart") {word(in+16)=1;observe();}
    else if (mode=="no-ready") {word(in+36)=0;observe();}
    else if (mode=="stop") {word(in+36)=10;observe();}
    else if (mode=="shutdown") {word(in+36)=130;observe();}
    else if (mode=="missing") {word(p+12)=head-p;observe();}
    else if (mode=="bad-inbound") {word(in+4)=2;observe();}
    else if (mode=="reacquire") {
        word(in+16)=1;observe();
        CHECK(!pong_modem_is_ready() && !pong_modem_is_powered());
        Sm8750SmcResult s{}; s.fid=0x42000205; s.arginfo=s.calls=1; s.args[0]=0x26;
        const auto next=r.runtime.generation();
        CHECK(next!=gen && !plr59_mpss_auth(gen,&s,r.now));
        CHECK(plr59_mpss_auth(next,&s,r.now)); s.args[0]=4;
        CHECK(plr59_mpss_auth(next,&s,r.now));observe();
        CHECK(pong_modem_is_ready());
    }
    else if (mode=="expiry") r.now+=12000;
    else if (mode=="before-expiry") r.now+=11999;
    else if (mode=="owner-stall") for(unsigned i=0;i<12;++i){r.now+=1000;observe();}
    else if (mode=="heartbeat") {r.now+=1000;observe();}
    else if (mode=="rollback") --r.now;
    else CHECK(mode=="ok");
    const bool allowed=mode=="ok" || mode=="before-expiry" || mode=="heartbeat";
    const bool ready=pong_modem_is_ready();
    CHECK(ready==(allowed || mode=="reacquire" || mode=="owner-stall"));
    const bool intact=gen==r.runtime.generation();
    Qmux extra{};
    const bool bind=plr59_qmux_bind(&r.owner,&extra);
    const bool direct=plr59_request(&r.owner,unsigned(Query::Device),200);
    const bool take=plr59_qmux_take(&r.mux,0,&r.result);
    const bool oldAnswer=take && r.result.outcome==Outcome::Answer && r.result.cards.ready;
    const bool queued=r.host(r.query(11,cid,0x47,31))==D::Queued;
    CHECK(r.a.head==sentBefore && r.sent.empty());
    printf("case=%-13s elapsed=%5d ready=%d sameGen=%d take=%d answer=%d queued=%d bind=%d direct=%d\n",
           mode.c_str(),int(int64_t(r.now)-int64_t(then)),ready,intact,take,oldAnswer,queued,bind,direct);
    if (fixed) {
        CHECK(oldAnswer==allowed && queued==allowed && bind==allowed && direct==allowed);
        if (!allowed) CHECK(!take && !r.result.cards.ready && !r.result.transaction);
    } else {
        CHECK(oldAnswer && queued);
        CHECK((direct && bind)==(mode=="ok" || mode=="before-expiry" || mode=="expiry" || mode=="rollback"));
    }
    plr59_stop(&r.owner);
    if (mode=="reacquire") CHECK(pong_modem_is_ready() && r.runtime.generation()!=gen);
}
