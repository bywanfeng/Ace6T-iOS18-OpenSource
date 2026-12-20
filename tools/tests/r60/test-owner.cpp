// SPDX-License-Identifier: BSD-2-Clause-Patent
// R2-02/03/04/06/07. No device files, identifiers or payload dumps.
#include "owner-peer.hpp"
#include <memory>

namespace {
constexpr uint8_t services[]={11,11,2,3};
constexpr uint32_t sources[]={client,client,0x5002,0x5003};
constexpr uint32_t ports[]={service,service,dms,nas};
const Bytes absent{2, 1,0,0,0,1,0,0,0,1,0, 1,0,0,0,0,0,0,0,0xff,0};

Bytes status(unsigned i, uint16_t tx, bool invalid=false) {
    if (i==0) {
        auto data=cards({card(7)});
        if (invalid) data[8]=9; // valid SDU and result, invalid card count
        return report(kCardStatus,data,tx);
    }
    if (i==1) {
        auto data=onlyTwo;
        if (invalid) data[0]=9;
        return report(kSlotStatus,data,tx);
    }
    auto body=ok;
    if (i==2 && invalid) append(body,tlv(0x11,{}));
    if (i==3) append(body,tlv(1,{1,2,2,0,uint8_t(invalid ? 2 : 1),8}));
    auto frame=qmi(2,tx,QueryState::message(i),body);
    put32(frame,12,ports[i]);
    put32(frame,28,sources[i]);
    return frame;
}

struct Peer : Rig {
    const QueryState &view() const { return owner.observations(); }
    Outcome job(unsigned i) const { return view().jobs[i].state; }
    D submit(unsigned i,uint8_t cid,uint8_t hostTx) {
        return host(query(services[i],cid,uint8_t(QueryState::message(i)),hostTx));
    }
    void sentQuery(unsigned i,unsigned tx) {
        checkQuery(sources[i],ports[i],QueryState::message(i),tx);
    }
    void complete(unsigned i,Outcome expected,uint8_t cid,uint8_t hostTx) {
        CHECK(mux.take(Query(i),result) && result.outcome==expected);
        CHECK(result.transaction==hostTx && result.cid==cid && result.service==services[i]);
        if (expected!=Outcome::Answer)
            CHECK(!result.cards.count && !result.slots.count && !result.network.valid &&
                  !result.identifierField);
        Qmux::Completion extra{};
        CHECK(!mux.take(Query(i),extra));
    }
    void expire(uint8_t cid,unsigned n,bool late) {
        for (unsigned tx=1;tx<=n;++tx) {
            CHECK(submit(0,cid,uint8_t(tx))==D::Queued);
            step();
            sentQuery(0,tx);
            now+=100; step();
            complete(0,Outcome::Timeout,cid,uint8_t(tx));
            if (late) {
                inject(status(0,tx)); inject(status(0,tx));
                CHECK(job(0)==Outcome::Timeout && !view().uim.cards.count);
                CHECK(!mux.take(Query::Card,result));
            }
        }
    }
};
template<class Test>
void run(Test test) {
    auto fixture=std::make_unique<Peer>();
    fixture->setup();
    test(*fixture);
    fixture->owner.stop();
}

void invalidThenValid(Peer &r) {
    for (unsigned i=0;i<4;++i) {
        const auto cid=r.alloc(services[i]);
        for (unsigned bad=0;bad<2;++bad) {
            const auto tx=uint16_t(2*i+bad+1);
            CHECK(r.submit(i,cid,43)==D::Queued);
            r.step(); r.sentQuery(i,tx);
            if (bad) {
                r.inject(status(i,tx,true));
                CHECK(r.job(i)==Outcome::Waiting && !r.mux.take(Query(i),r.result));
            }
            r.inject(status(i,tx));
            r.inject(status(i,tx));
            r.now+=110; r.step();
            r.complete(i,Outcome::Answer,cid,43);
            CHECK(r.sent.empty());
        }
    }
}

Bytes resume(uint32_t to) {
    auto p=control(7);
    put32(p,12,service); put32(p,24,ap); put32(p,28,to);
    put32(p,36,peer); put32(p,40,service);
    return p;
}
void busy(Peer &r,bool first,unsigned head) {
    const auto u=r.alloc(11),n=r.alloc(3),d=r.alloc(2);
    r.expire(u,10,false);
    auto pair=[&] {
        CHECK(r.submit(head,u,60)==D::Queued);
        CHECK(r.submit(head^1,u,61)==D::Queued);
    };
    if (first) pair();
    CHECK(r.submit(3,n,62)==D::Queued && r.submit(2,d,63)==D::Queued);
    if (!first) pair();
    for (unsigned i=0;i<25;++i) r.step();
    CHECK(r.job(0)==Outcome::Queued && r.job(1)==Outcome::Queued);
    CHECK(r.job(2)==Outcome::Waiting && r.job(3)==Outcome::Waiting && r.sent.size()==2);
    r.sentQuery(3,first?13:11); r.sentQuery(2,first?14:12);
    r.inject(resume(0x5002));  // a different client cannot acknowledge UIM
    CHECK(r.sent.empty());
    r.inject(status(0,3));    // exactly one old physical receipt
    r.sentQuery(head,first?11:13);
    CHECK(r.job(head)==Outcome::Waiting && r.job(head^1)==Outcome::Queued);
    r.inject(status(0,3));
    CHECK(r.sent.empty() && !r.view().uim.cards.count);
    r.inject(resume(client));
    r.sentQuery(head^1,first?12:14);
    CHECK(r.sent.empty() && r.job(0)==Outcome::Waiting && r.job(1)==Outcome::Waiting);
    for (unsigned i=0;i<4;++i) {
        const auto tx=r.view().jobs[i].transaction;
        r.inject(status(i,tx));
        r.complete(i,Outcome::Answer,i<2?u:i==2?d:n,i<2?(i==head?60:61):i==2?63:62);
    }
    CHECK(r.view().uim.mappedReady()==2);
}

void restart(Peer &r,unsigned i,unsigned op,bool bindFirst,bool answered) {
    const auto u=r.alloc(11),d=r.alloc(2),n=r.alloc(3);
    const uint8_t cids[]={u,u,d,n};
    for (unsigned k=0;k<4;++k) CHECK(r.submit(k,cids[k],40+k)==D::Queued);
    r.step();
    for (unsigned k=0;k<4;++k) r.sentQuery(k,k+1);
    if (answered) for (unsigned k=0;k<4;++k) r.inject(status(k,k+1));
    const auto before=r.view().route(i);
    const auto session=r.view().uim.session;
    r.inject(control(op,services[i],1,ports[i]));
    r.inject(control(4,services[i],1,ports[i]));
    CHECK(r.view().route(i)!=before && r.view().uim.session==session);
    if (bindFirst) CHECK(r.owner.bindHost(r.mux));
    CHECK(r.submit(i,cids[i],90)==(bindFirst ? D::Denied : D::Offline));
    for (unsigned k=0;k<4;++k) {
        r.inject(status(k,k+1));
        r.complete(k,services[k]==services[i]?Outcome::Failure:Outcome::Answer,cids[k],40+k);
    }
    if (!bindFirst) CHECK(r.owner.bindHost(r.mux));
    CHECK(!r.owner.bindHost(r.mux));
    const auto fresh=r.alloc(services[i]);
    CHECK(fresh!=cids[i] && r.submit(i,cids[i],91)==D::Denied);
    CHECK(r.submit(i,fresh,92)==D::Queued);
    r.step(); r.sentQuery(i,5);
    r.inject(status(i,i+1));
    CHECK(!r.mux.take(Query(i),r.result) && r.job(i)==Outcome::Waiting);
    r.inject(status(i,5)); r.complete(i,Outcome::Answer,fresh,92);
}

void allocationAfterRemoval(Peer &r) {
    const auto n=r.alloc(3);
    const auto old=r.alloc(11);
    for (unsigned i=2;i<Qmux::capacity;++i) r.alloc(11);
    CHECK(r.submit(0,old,17)==D::Queued);
    r.inject(control(5)); // removed before this query was put on the wire
    CHECK(r.sent.empty());
    r.inject(control(4));
    // An allocation may be the first host operation after endpoint recovery.
    // Free old CID slots, keep the failed host transaction for its caller.
    const auto fresh=r.alloc(11);
    CHECK(fresh>Qmux::capacity && r.submit(0,old,18)==D::Denied);
    CHECK(r.submit(0,fresh,18)==D::Busy);
    r.complete(0,Outcome::Failure,old,17);
    CHECK(r.owner.bindHost(r.mux));
    CHECK(r.submit(0,fresh,18)==D::Queued && r.submit(3,n,19)==D::Queued);
    r.step(); r.sentQuery(0,2); r.sentQuery(3,3);
    r.inject(status(0,2)); r.inject(status(3,3));
    r.complete(0,Outcome::Answer,fresh,18); r.complete(3,Outcome::Answer,n,19);
}
void linkSession() {
    // Reconnect at the same numerical node/ports without touching QMUX in
    // between. This is a full legacy Link reset, unlike a UIM route change.
    static Link link{};
    Qmux mux{};
    Qmux::Reply reply{};
    Qmux::Completion result{};
    link.open=true;
    reset(link.uim,ap,client);
    auto inject=[&](const Bytes &p) { link.ingest(p.data(),unsigned(p.size())); };
    auto connect=[&]() {
        inject(control(2)); inject(control(4)); inject(control(4,3,1,nas));
        link.helloSent=true;
        CHECK(mux.bind(link));
    };
    auto submit=[&](const Bytes &p) { return mux.submit(0,p.data(),p.size(),100,reply); };
    const Bytes alloc{1,15,0,0,0,0,0,7,0x22,0,4,0,1,1,0,3};
    connect();
    CHECK(submit(alloc)==D::Control && reply.length==24);
    const auto old=reply.bytes[23];
    const Bytes query{1,12,0,0,3,old,0,5,0,0x24,0,0,0};
    CHECK(submit(query)==D::Queued);
    const auto session=link.uim.session;
    inject(control(3));
    connect();
    CHECK(session!=link.uim.session && submit(query)==D::Denied);
    CHECK(!mux.take(Query::Serving,result));
    CHECK(submit(alloc)==D::Control && reply.length==24 && reply.bytes[23]!=old);
}

void barriers(Peer &r,bool physical,bool answered) {
    const auto cid=r.alloc(11);
    CHECK(r.submit(0,cid,70)==D::Queued && r.submit(1,cid,71)==D::Queued);
    r.step(); r.sentQuery(0,1); r.sentQuery(1,2);
    const auto sample=r.view().uim.sample;
    r.inject(report(physical?0x48:0x32,{9}));
    CHECK(r.view().uim.sample==sample && r.job(0)==Outcome::Waiting && r.job(1)==Outcome::Waiting);
    if (answered) { r.inject(status(0,1)); r.inject(status(1,2)); }
    r.inject(physical ? report(0x48,absent) : report(0x32,cards({emptyCard})));
    r.inject(status(0,1)); r.inject(status(1,2));
    const auto &s=r.view().uim;
    CHECK(s.sample!=sample && !s.mappedReady() && !s.cards.ready && !s.slots.present);
    CHECK(physical ? (s.slots.absent==3 && !s.cards.count) : (s.cards.absent==1 && !s.slots.count));
    r.complete(0,Outcome::Indication,cid,70); r.complete(1,Outcome::Indication,cid,71);
    r.inject(report(0x48,onlyTwo));
    CHECK(r.submit(0,cid,72)==D::Queued); r.step(); r.sentQuery(0,3);
    r.inject(status(0,1)); CHECK(!s.mappedReady());
    r.inject(status(0,3)); r.complete(0,Outcome::Answer,cid,72);
    CHECK(s.mappedReady()==2);
}
void mapping(Peer &r) {
    const auto cid=r.alloc(11);
    auto pair=[&](const Bytes &logical,const Bytes &physical,bool reverse,bool conflict,uint8_t expected) {
        // Requery both dimensions, without reusing a host completion.
        CHECK(r.submit(0,cid,71)==D::Queued && r.submit(1,cid,72)==D::Queued);
        const uint16_t tx=r.view().highWater;
        r.step(); r.sentQuery(0,tx-1); r.sentQuery(1,tx);
        const auto c=report(kCardStatus,logical,tx-1),s=report(kSlotStatus,physical,tx);
        r.inject(reverse?s:c); r.inject(reverse?c:s);
        for (unsigned k=0;k<2;++k) r.complete(k,conflict?Outcome::Failure:Outcome::Answer,cid,71+k);
        const auto &u=r.view().uim;
        CHECK(u.mappedReady()==expected);
        if (conflict) CHECK(!u.cards.count && !u.slots.count);
    };
    Bytes dual=onlyTwo;
    dual[1]=2; dual[5]=1; dual[9]=2; // reversed logical order
    Bytes unmapped=onlyTwo;
    unmapped[19]=0xff;
    Bytes normal=onlyTwo;
    normal[19]=2;
    for (bool reverse:{false,true}) {
        pair(cards({card(7)}),absent,reverse,true,0);
        pair(cards({emptyCard}),onlyTwo,reverse,true,0);
        pair(cards({card(7)}),unmapped,reverse,false,0);
        pair(cards({card(7)}),onlyTwo,reverse,false,2);
        pair(cards({emptyCard,card(7)}),normal,reverse,false,2);
        pair(cards({card(2),card(7)}),dual,reverse,false,1);
        pair(cards({card(7),card(7)}),dual,reverse,false,3);
    }
}
} // namespace

int main() {
    run(invalidThenValid);
    run(allocationAfterRemoval);
    linkSession();
    for (bool first:{false,true}) {
        for (unsigned head=0;head<2;++head) run([&](Peer &r){ busy(r,first,head); });
        for (bool answered:{false,true}) {
            run([&](Peer &r){ barriers(r,first,answered); });
            for (unsigned serviceIndex:{0u,2u,3u}) for (unsigned op:{5u,6u})
                run([&](Peer &r){ restart(r,serviceIndex,op,first,answered); });
        }
    }
    run(mapping);
    run([](Peer &r) {
        const auto cid=r.alloc(11);
        r.expire(cid,10,true);
        CHECK(r.submit(0,cid,80)==D::Queued);
        r.step(); r.sentQuery(0,11);
    });
    std::printf("PASS R60 owner QMUX, retries, backpressure, route lifetimes and UIM mapping, %u checks\n",checks);
}
