// SPDX-License-Identifier: BSD-2-Clause-Patent
// Independent RAM peer. The only DMS field-present fixture is a boolean.
#include "mpss-fixtures.hpp"
#include "PlrMpssQmux.hpp"
#include <algorithm>
using D = Qmux::Disposition;
constexpr uint32_t dms = service + 1, nas = service + 2;

static Bytes ctl(uint8_t svc, uint8_t cid = 0) {
    if (cid) return {1,16,0,0,0,0,0,8,0x23,0,5,0,1,2,0,svc,cid};
    return {1,15,0,0,0,0,0,7,0x22,0,4,0,1,1,0,svc};
}
static Bytes readOnly(uint8_t svc, uint8_t cid, uint16_t tx, uint16_t msg) {
    Bytes b{1,12,0,0,svc,cid,0};
    word(b,tx); word(b,msg); word(b,0);
    return b;
}

struct Ring {
    uint32_t head, tail;
    uint8_t bytes[16384];
    PlrMpssGlinkFifo view() { return {&head,&tail,bytes,sizeof(bytes)}; }
};
struct Test {
    Ring a,b;
    PlrMpssGlink apBus, peerBus;
    PlrMpssGlinkChannel *remote;
    Link link;
    uint8_t peerPool[Link::kStorage];
    uint64_t clock;
    unsigned queries;
    Qmux mux;
    Qmux::Reply reply;
    Qmux::Completion result;

    static void receive(void *env, PlrMpssGlinkChannel *, const uint8_t *p, uint32_t n) {
        Test &t = *static_cast<Test *>(env);
        CHECK(n >= 32);
        if (detail::u32(p+4) == 2) return;
        CHECK(detail::u32(p+4) == 1 && detail::u32(p+12) == client && n == 40);
        CHECK(detail::u32(p+20) == 7 && detail::u32(p+24) == peer);
        CHECK(!p[32] && !detail::u16(p+37) && detail::u16(p+33) == ++t.queries);
        const auto m = detail::u16(p+35);
        CHECK(m == 0x2f || m == 0x47 || m == 0x24 || m == 0x25);
        CHECK(detail::u32(p+28) == (m == 0x24 ? nas : m == 0x25 ? dms : service));
    }
    void step() {
        CHECK(link.poll(++clock));
        CHECK(plr_mpss_glink_poll(&peerBus) >= 0);
    }
    void send(const Bytes &b) {
        CHECK(plr_mpss_glink_send(&peerBus,remote,b.data(),uint32_t(b.size())) == PlrMpssGlinkOk);
        step();
    }
    D submit(const Bytes &v, unsigned ch=0, uint32_t ms=500) {
        return mux.submit(ch,v.data(),v.size(),ms,reply);
    }
    uint8_t allocate(uint8_t svc, unsigned ch=0) {
        CHECK(submit(ctl(svc),ch) == D::Control && reply.length == 24);
        const auto id = reply.bytes[23];
        const Bytes answer{1,23,0,0x80,0,0,1,7,0x22,0,12,0,2,4,0,0,0,0,0,1,2,0,svc,id};
        CHECK(id && id != 255 && std::equal(answer.begin(),answer.end(),reply.bytes));
        return id;
    }
    void release(uint8_t svc, uint8_t cid, unsigned ch=0) {
        CHECK(submit(ctl(svc,cid),ch) == D::Control && reply.length == 24);
        CHECK(reply.bytes[7] == 8 && reply.bytes[8] == 0x23 && reply.bytes[22] == svc && reply.bytes[23] == cid);
    }
    void start() {
        CHECK(!mux.bind(link));
        CHECK(submit(ctl(11)) == D::Offline);
        plr_mpss_glink_init(&apBus,a.view(),b.view(),nullptr,nullptr);
        plr_mpss_glink_init(&peerBus,b.view(),a.view(),nullptr,nullptr);
        CHECK(link.attach(apBus,ap,client));
        const PlrMpssGlinkClient callbacks{nullptr,receive};
        remote = plr_mpss_glink_channel(&peerBus,"IPCRTR",17408,10,peerPool,&callbacks,this,0);
        CHECK(remote);
        for (unsigned i=0;i<24;++i) step();
        CHECK(!mux.bind(link));
        send(control(4)); send(control(2));
        CHECK(mux.bind(link) && !mux.bind(link));
        CHECK(submit(ctl(2)) == D::Offline);
        send(control(4,2,1,dms));
        send(control(4,3,1,nas));
    }
    void reject() {
        CHECK(mux.submit(0,nullptr,12,5,reply) == D::Invalid);
        CHECK(submit(ctl(1)) == D::Control && reply.length == 19 && reply.bytes[17] == 31);
        CHECK(submit(ctl(11),Qmux::channels) == D::Invalid);
        CHECK(submit(ctl(3,1)) == D::Control && reply.bytes[17] == 7);
        for (const auto &f : {ctl(11),ctl(11,1),readOnly(11,1,1,0x47)}) {
            for (size_t i=0;i<f.size();++i) {
                Bytes b(f.begin(),f.begin()+i);
                if (i > 2) b[1] = uint8_t(i-1);
                CHECK(submit(b) == D::Invalid);
            }
            auto extra = f;
            extra.push_back(0); ++extra[1];
            CHECK(submit(extra) == D::Invalid);
            for (unsigned i : {0,1,2,3,6,10,11}) {
                auto x = f; x[i] ^= 0x80;
                CHECK(submit(x) != D::Queued && !reply.length);
            }
        }
        for (auto i : {5,7,8,9,12,13,14}) {
            auto x = ctl(11); x[i] = i == 7 ? 0 : 0xee;
            CHECK(submit(x) != D::Control);
        }
        CHECK(link.highWater == 0);
        for (unsigned s=0;s<256;++s) {
            if (s==11 || s==2 || s==3) continue;
            CHECK(submit(ctl(uint8_t(s))) == D::Control && reply.length == 19 && reply.bytes[17] == 31);
            if (s) CHECK(submit(readOnly(uint8_t(s),1,1,0x2f)) == D::Denied);
        }
        for (uint8_t s : {11,2,3}) {
            const auto c = allocate(s);
            auto f = readOnly(s,c,1,0);
            for (unsigned n=0;n<65536;++n) {
                if ((s==11 && (n==0x2f || n==0x47)) || (s==3 && n==0x24) || (s==2 && n==0x25)) continue;
                f[9] = uint8_t(n); f[10] = uint8_t(n >> 8);
                CHECK(submit(f) == D::Denied && !reply.length && !link.highWater);
            }
            release(s,c);
        }
        for (unsigned n=0;n<65536;++n) {
            if (n==0x22 || n==0x23) continue;
            auto f = ctl(11);
            f[8] = uint8_t(n); f[9] = uint8_t(n >> 8);
            CHECK(submit(f) == D::Denied && !reply.length);
        }
    }
    void route() {
        const uint8_t u = allocate(11), v = allocate(11,1), d = allocate(2), s = allocate(3);
        const auto cardReq = readOnly(11,u,0xbeef,0x2f), slotReq = readOnly(11,v,0xbeef,0x47);
        const auto deviceReq = readOnly(2,d,2,0x25), nasReq = readOnly(3,s,2,0x24);
        CHECK(submit(cardReq,1) == D::Denied && submit(readOnly(3,u,2,0x24)) == D::Denied);
        CHECK(submit(cardReq,0,0) == D::Invalid && submit(cardReq,0,30001) == D::Invalid);
        CHECK(submit(readOnly(11,u,0,0x2f)) == D::Invalid);
        auto tlvReq = cardReq;
        append(tlvReq,{1,1,0,0}); tlvReq[1] += 4; tlvReq[11] = 4;
        CHECK(submit(tlvReq) == D::Invalid && !link.highWater);
        CHECK(submit(cardReq) == D::Queued && !reply.length && submit(cardReq) == D::Busy);
        CHECK(submit(readOnly(11,v,1,0x2f),1) == D::Busy);
        CHECK(submit(readOnly(11,u,0xbeef,0x47)) == D::Busy);
        CHECK(submit(slotReq,1) == D::Queued && submit(deviceReq) == D::Queued && submit(nasReq) == D::Queued);
        CHECK(submit(ctl(11,u)) == D::Busy);
        CHECK(!mux.take(Query::Card,result));
        step();
        CHECK(queries == 4);
        auto body = ok;
        append(body,tlv(1,{1,1,2,2,1,8}));
        auto serving = qmi(2,4,0x24,body);
        put32(serving,12,dms);
        send(serving);
        CHECK(!mux.take(Query::Serving,result));
        put32(serving,12,nas); send(serving);
        CHECK(mux.take(Query::Serving,result) && result.outcome == Outcome::Answer &&
              result.network.valid && result.network.registration == 1 && result.network.psAttach == 2 &&
              result.cid == s && result.transaction == 2 && !result.cards.count && !result.identifierField);
        auto device = qmi(2,3,0x25,ok);
        put32(device,12,dms); send(device);
        CHECK(mux.take(Query::Device,result) && result.outcome == Outcome::Answer && !result.identifierField);
        send(report(0x47,onlyTwo,1));
        CHECK(!mux.take(Query::Slot,result));
        send(report(0x47,onlyTwo,2));
        CHECK(mux.take(Query::Slot,result) && result.outcome == Outcome::Answer && result.slots.present == 2 &&
              result.channel == 1 && result.cid == v && result.transaction == 0xbeef);
        send(report(0x2f,cards({card(7)}),1));
        CHECK(submit(cardReq) == D::Busy);
        CHECK(mux.take(Query::Card,result) && result.cards.ready == 1 && result.cid == u && result.channel == 0 &&
              result.service == 11 && !result.slots.count && result.transaction == 0xbeef);
        CHECK(!mux.take(Query::Card,result) && !result.cards.ready);
        release(11,v,1);
        CHECK(submit(slotReq,1) == D::Denied);
        CHECK(submit(ctl(11,u),1) == D::Control && reply.bytes[17] == 7);
        CHECK(submit(cardReq) == D::Queued); step();
        send(report(0x32,cards({emptyCard})));
        CHECK(mux.take(Query::Card,result) && result.outcome == Outcome::Indication && !result.cards.count);
        send(report(0x2f,cards({card(7)}),5));
        CHECK(!mux.take(Query::Card,result));
        CHECK(submit(cardReq,0,2) == D::Queued); step(); step();
        CHECK(mux.take(Query::Card,result) && result.outcome == Outcome::Timeout && !result.cards.count);
        CHECK(submit(cardReq) == D::Queued); step();
        send(qmi(2,7,0x2f,failure));
        CHECK(mux.take(Query::Card,result) && result.outcome == Outcome::Failure && !result.cards.count);
        CHECK(submit(deviceReq) == D::Queued); step();
        // Test the bridge's positive branch without constructing an identifier.
        link.identifierField = true; link.jobs[2].state = Outcome::Answer;
        CHECK(mux.take(Query::Device,result) && result.identifierField && !result.network.valid);
        CHECK(!mux.take(Query::Device,result) && !result.identifierField);
        CHECK(submit(nasReq) == D::Queued); step();
        send(control(5,3,1,nas));
        CHECK(mux.take(Query::Serving,result) && result.outcome == Outcome::Failure && !result.network.valid);
        send(control(4,3,2,nas));
        CHECK(submit(nasReq) == D::Offline);
        CHECK(submit(cardReq) == D::Queued);
        send(report(0x32,cards({emptyCard})));
        CHECK(link.jobs[0].state == Outcome::Waiting && !mux.take(Query::Card,result) && queries == 10);
        send(report(0x2f,cards({card(7)}),10));
        CHECK(mux.take(Query::Card,result) && result.outcome == Outcome::Answer && result.cards.ready == 1);
        CHECK(submit(cardReq) == D::Queued);
        send(control(3));
        CHECK(!mux.take(Query::Card,result));
        send(control(2)); send(control(4));
        CHECK(mux.bind(link) && submit(cardReq) == D::Denied);
        CHECK(allocate(11) != u);
        ++link.uim.localPort;
        CHECK(submit(ctl(11)) == D::Offline);
    }
    void limits() {
        Qmux other;
        CHECK(other.bind(link));
        uint8_t ids[Qmux::capacity]{};
        for (auto &id : ids) {
            CHECK(other.submit(0,ctl(11).data(),16,50,reply) == D::Control && reply.length == 24);
            id = reply.bytes[23];
        }
        CHECK(other.submit(0,ctl(11).data(),16,50,reply) == D::Control && reply.bytes[17] == 5);
        for (auto id : ids) CHECK(other.submit(0,ctl(11,id).data(),17,50,reply) == D::Control && reply.length == 24);
        for (unsigned j=Qmux::capacity+1;j<=254;++j) {
            CHECK(other.submit(0,ctl(11).data(),16,50,reply) == D::Control && reply.bytes[23] == j);
            if (j == 254) {
                link.highWater = 65535;
                CHECK(other.submit(0,readOnly(11,254,1,0x2f).data(),13,50,reply) == D::Exhausted);
            }
            CHECK(other.submit(0,ctl(11,uint8_t(j)).data(),17,50,reply) == D::Control && reply.length == 24);
        }
        CHECK(other.submit(0,ctl(11).data(),16,50,reply) == D::Control && reply.bytes[17] == 5);
    }
};
int main() {
    static Test t{};
    t.start(); t.reject(); t.route(); t.limits();
    std::printf("PASS QMUX, %u checks, %u RAM queries, %zu bytes state, no hardware\n",
                checks,t.queries,sizeof(Qmux));
    return 0;
}
