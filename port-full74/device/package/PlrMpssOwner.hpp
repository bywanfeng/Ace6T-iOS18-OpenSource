// SPDX-License-Identifier: BSD-2-Clause-Patent
// Offline integration target. One serialized MPSS worker, one channel, no
// activation from the production PMIC observer. No allocation or raw logging.
#pragma once
#include "PlrMpssPong.hpp"
#include "PlrModemRuntime.hpp"
#include "PlrMpssQmux.hpp"
#include "PlrMpssTftp.hpp"
#include "PlrRmtfsQrtr.hpp"

namespace plrmpss {
class Owner {
    using Clock=uint64_t (*)(const void *);
    Clock clock{};
    const void *clockContext{};
    Runtime *radio{};
    unsigned boot{}, session{};
    bool tftpBound{}, serving{}, lost{};
    uint32_t pinnedUimSample{};
    plrrmtfs::QmiServer *storage{};
    plrrmtfs::QrtrService<PongTransport> files{};
    Tftp catalog{};
    PongTransport transport{};
    QueryState state{};
    static uint32_t local(unsigned i) { return i<2 ? 0x5001u : 0x5000u+i; }
    static Owner &self(void *p) { return *static_cast<Owner *>(p); }
    bool valid() const {
        return !lost && radio && boot==radio->generation() && radio->powered(state.now);
    }
    // A PMIC observation can invalidate the modem before our next GLINK poll.
    // Also reject a stalled transport even if PMIC heartbeats are still fresh.
    static bool hostCurrent(const void *ctx,uint64_t &when) {
        const auto &o=*static_cast<const Owner *>(ctx);
        if (o.lost || !o.radio || !o.clock || o.boot!=o.radio->generation() ||
            o.session!=o.transport.generation || !o.transport.online()) return false;
        when=o.clock(o.clockContext);
        return Runtime::currentAt(when,o.state.now) &&
            o.radio->powered(when) && o.radio->ready(when);
    }
    void cancelTx(unsigned i) {
        const auto &job=state.jobs[i];
        if (job.state==Outcome::Waiting)
            transport.forget(local(i),state.dest(i).port,job.transaction);
    }
    static void removed(void *ctx,uint32_t port) {
        auto &o=self(ctx);
        o.files.remove(port);
        o.catalog.remove(port);
    }
    static void link(void *ctx,bool up) {
        auto &o=self(ctx);
        if (!up) { o.transport.broken=true; o.invalidate(); return; }
        if (!o.valid()) return;
        o.session=o.transport.generation;
        auto &u=o.state.uim;
        reset(u,o.transport.localNode,local(0));
        u.hello=true;
        u.peer=o.transport.peerNode;
    }
    static void server(void *ctx,const PongQrtrServer *s,bool add) {
        auto &o=self(ctx);
        if (!o.valid() || !s || s->node!=o.transport.peerNode) return;
        auto &q=o.state;
        Endpoint ep{s->node,s->port,s->instance};
        if (s->service==11) {
            uint8_t notice[20]{};
            Link::put(notice+4,s->service);
            Link::put(notice+8,s->instance);
            Link::put(notice+12,s->node);
            Link::put(notice+16,s->port);
            const auto prev=q.uim.uim;
            const auto gen=q.uim.generation;
            detail::server(q.uim,notice,s->node,add);
            if (gen!=q.uim.generation) {
                for (unsigned i=0;i<2;++i) {
                    o.transport.forget(local(i),prev.port,q.jobs[i].transaction);
                    q.clear(i);
                }
            }
        } else if (s->service==2 || s->service==3) {
            Endpoint &slot=s->service==2 ? q.dms : q.nas;
            if (detail::same(ep,slot)!=add) {
                o.cancelTx(s->service);
                q.setExtra(s->service,add ? ep : Endpoint{});
            }
        } else o.radio->service(s->service,ep,add);
    }
    static bool allow(void *ctx,uint32_t id,uint32_t client,uint32_t node,uint32_t port,
                      const void *data,uint32_t n) {
        auto &o=self(ctx);
        if (!o.valid() || o.session!=o.transport.generation || node!=o.transport.peerNode) return false;
        if (id==14) return o.files.allow(id,client,node,port,data,n);
        if (id==4096) return o.catalog.allow(id,client,node,port,data,n);
        if (!o.radio->ready(o.state.now)) return false;
        const auto *p=static_cast<const uint8_t *>(data);
        if (id==0x1a) return client==Runtime::kWdaLocal && o.radio->allowed(p,n);
        if (n!=7) return false;
        for (unsigned i=0;i<4;++i) {
            const auto &j=o.state.jobs[i];
            if (local(i)==client && j.state==Outcome::Queued && j.transaction==detail::u16(p+1) &&
                o.state.dest(i).port==port && QueryState::message(i)==detail::u16(p+3)) return true;
        }
        return false;
    }
    static bool receive(void *ctx,uint32_t client,uint32_t node,uint32_t port,
                        const void *data,uint32_t n) {
        auto &o=self(ctx);
        if (!o.valid() || o.session!=o.transport.generation || node!=o.transport.peerNode) return false;
        if (client==plrrmtfs::kPort)
            return o.files.receive(o.session,client,node,port,data,n);
        if (PongTransport::filePort(client)) return Tftp::receive(&o.catalog,client,node,port,data,n);
        auto &q=o.state;
        if (!o.radio->ready(q.now) || n<7 || n>kMaxPayload) return false;
        const auto *p=static_cast<const uint8_t *>(data);
        if (client==Runtime::kWdaLocal) return o.radio->receive(node,port,p,n,q.now);
        if (client==local(0) && port==q.uim.uim.port) {
            const uint16_t msg=detail::u16(p+3);
            const unsigned i=(msg==kCardStatus || msg==0x32) ? 0u : 1u;
            const auto before=q.uim.sample;
            const auto event=detail::qmi(q.uim,p,n);
            if (q.uim.sample!=before) {
                o.cancelTx(0);
                o.cancelTx(1);
            }
            return q.finishUim(i,event,p[0]==4);
        }
        for (unsigned i=2;i<=3;++i) {
            if (client!=local(i) || port!=q.dest(i).port || q.jobs[i].state!=Outcome::Waiting) continue;
            q.parse(i,p,n);
            return q.jobs[i].state!=Outcome::Waiting;
        }
        return false;
    }
    void invalidate() {
        if (lost) return;
        lost=state.broken=true;
        state.open=state.helloSent=false;
        files.shutdown();
        if (storage && !serving) storage->shutdown();
        storage=nullptr;
        catalog.unbind();
        tftpBound=serving=false;
        if (radio && boot==radio->generation()) radio->reset();
        for (unsigned i=0;i<4;++i) state.clear(i);
        state.clearExtras();
        reset(state.uim,transport.localNode,local(0));
    }
    bool pumpQueries() {
        // One bounded pass. A blocked QRTR destination must preserve its
        // own FIFO (including both UIM requests) without starving other ports.
        // A one-shot worker must not transmit a queued pair after this
        // poll's RX invalidated its sample. Other owners allow a queued
        // query to use the new sample. DMS and NAS are independent.
        unsigned blocked=pinnedUimSample && pinnedUimSample!=state.uim.sample ? 3u : 0u;
        for (unsigned attempt=0;attempt<4;++attempt) {
            unsigned i=4;
            for (unsigned k=0;k<4;++k) if (!(blocked&(1u<<k)) &&
                state.jobs[k].state==Outcome::Queued &&
                (i==4 || state.jobs[k].transaction<state.jobs[i].transaction)) i=k;
            if (i==4) return true;
            auto &job=state.jobs[i];
            const auto ep=state.dest(i);
            const auto msg=QueryState::message(i);
            uint8_t packet[7]={0,uint8_t(job.transaction),uint8_t(job.transaction>>8),
                               uint8_t(msg),uint8_t(msg>>8),0,0};
            int rc=transport.send(local(i),ep.node,ep.port,packet,sizeof packet);
            if (rc==EAGAIN) {
                for (unsigned k=0;k<4;++k) {
                    const auto other=state.dest(k);
                    if (ep.node==other.node && ep.port==other.port) blocked|=1u<<k;
                }
                continue;
            }
            if (rc) return false;
            if (i<2 && !expect(state.uim,msg,job.transaction,state.now,
                               job.deadlineMs-uint32_t(state.now-job.began))) return false;
            job.state=Outcome::Waiting;
        }
        return true;
    }
public:
    Owner() = default;
    Owner(const Owner&)=delete;
    Owner &operator=(const Owner&)=delete;
    const QueryState &observations() const { return state; }
    // Only the paired one-shot client pins a nonzero sample until stop().
    uint32_t pinUimSample() { return pinnedUimSample=state.uim.sample; }
    // A fresh worker can inherit the previous high-water mark for the same
    // local QRTR port. No on-wire generation exists. Never rewind this value.
    bool inheritTransactions(uint16_t highest) {
        if (radio || lost || highest < state.highWater) return false;
        state.highWater = highest;
        return true;
    }
    bool bindCatalog(const uint8_t *data,size_t n,plrmcfg::Hash hash) {
        if (radio || lost || tftpBound) return false;
        tftpBound=catalog.bindPacked(data,n,hash);
        return tftpBound;
    }
    bool bindOem(const uint8_t *data,size_t n) {
        return !radio && !lost && tftpBound && catalog.bindOem(data,n);
    }
    // Fresh GLINK ownership must be established externally. Reject inherited
    // channels, missing authentication and mismatched RAM leases. Single use.
    bool attach(Runtime &r,PlrMpssGlink &g,uint32_t ap,uint32_t peer,uint64_t ms,
                plrrmtfs::QmiServer *backing=nullptr,bool exclusive=false,
                Clock readClock=nullptr,const void *ctx=nullptr) {
        if (radio || lost || !exclusive || !readClock || !r.powered(ms) ||
            (backing && (!backing->ready() || backing->node()!=peer))) return false;
        const auto now=readClock(ctx);
        if (!Runtime::currentAt(now,ms) || !r.powered(now)) return false;
        const PongHooks h{this,allow,server,receive,link,0,0,removed};
        if (!transport.attach(g,ap,peer,h,true)) return false;
        storage=backing;
        clock=readClock;
        clockContext=ctx;
        state.now=now;
        state.guard=hostCurrent;
        state.guardContext=this;
        radio=&r;
        boot=r.generation();
        return true;
    }
    bool bindHost(Qmux &mux) {
        return radio && !lost && mux.bind(state);
    }
    bool request(Query kind,uint32_t waitMs) {
        return radio && !lost &&
            state.highWater<0xffff && state.request(kind,uint16_t(state.highWater+1),waitMs);
    }
    // Called on the owner thread before the backing store or FIFOs are released.
    void stop() { invalidate(); transport.stop(); }
    bool poll(uint64_t supplied) {
        if (!clock || !radio || lost) { stop(); return false; }
        const auto ms=clock(clockContext);
        if (supplied<state.now || !Runtime::currentAt(ms,supplied) ||
            !Runtime::currentAt(ms,state.now)) { stop(); return false; }
        state.now=ms;
        if (!valid()) { stop(); return false; }
        tick(state.uim,ms);
        for (unsigned i=0;i<4;++i) {
            auto &j=state.jobs[i];
            if ((j.state==Outcome::Queued || j.state==Outcome::Waiting) && ms-j.began>=j.deadlineMs) {
                const auto tx=j.transaction;
                cancelTx(i);
                state.clear(i);
                j.transaction=tx;
                j.state=Outcome::Timeout;
            }
        }
        if (!transport.poll() || lost) { stop(); return false; }
        state.open=state.helloSent=transport.online() && radio->ready(ms);
        if (!transport.online()) return true;
        if (session!=transport.generation) { stop(); return false; }
        if (!serving) {
            if ((tftpBound && !catalog.start(transport,transport.peerNode)) ||
                (storage && !files.attach(transport,*storage,session))) { stop(); return false; }
            serving=true;
        }
        if (storage) {
            const int rc=files.poll(session);
            if (rc && rc!=EAGAIN) { stop(); return false; }
        }
        if (tftpBound && !catalog.poll(transport,ms)) { stop(); return false; }
        if (radio->ready(ms)) {
            radio->poll(transport,ms);
            if (!valid() || !pumpQueries()) { stop(); return false; }
        }
        return true;
    }
};
} // namespace plrmpss
