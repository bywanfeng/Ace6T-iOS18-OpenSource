// SPDX-License-Identifier: BSD-2-Clause-Patent
// Optional integration test. Only two process-local GLINK FIFOs and the checked C11 catalog.
#pragma once
#include "PlrMpssPong.hpp"
#include <deque>

namespace tftp_host {
using namespace plrmpss;
constexpr uint32_t Ap = 7;
struct Ring {
    uint32_t head, tail;
    uint8_t bytes[16384];
    PlrMpssGlinkFifo get() { return {&head,&tail,bytes,sizeof bytes}; }
};
struct Loop {
    Ring a{}, b{};
    PlrMpssGlink host{}, modem{};
    PongTransport wire{};
    Tftp policy{};
    uint8_t pool[Link::kStorage]{};
    PlrMpssGlinkChannel *other = nullptr;
    std::deque<Bytes> inbound;
    unsigned grants = 0, deletes = 0, releases = 0;
    uint64_t ms = 0;
    bool active = false, hold = false;
    uint32_t delayed = 0;

    static void capture(void *ctx, PlrMpssGlinkChannel *, const uint8_t *data, uint32_t n) {
        static_cast<Loop *>(ctx)->inbound.emplace_back(data,data+n);
    }
    static bool allow(void *ctx, uint32_t svc, uint32_t local, uint32_t node, uint32_t port,
                      const void *p, uint32_t n) {
        auto &s = *static_cast<Loop *>(ctx);
        const bool ok = s.policy.allow(svc,local,node,port,p,n);
        if (ok) ++s.grants;
        return ok;
    }
    static bool receive(void *ctx, uint32_t local, uint32_t node, uint32_t port, const void *p, uint32_t n) {
        return Tftp::receive(&static_cast<Loop *>(ctx)->policy,local,node,port,p,n);
    }
    static void state(void *ctx, bool up) {
        auto &s = *static_cast<Loop *>(ctx);
        if (!up) { s.policy.offline(); s.active = false; }
    }
    static void removed(void *ctx, uint32_t port) {
        auto &s = *static_cast<Loop *>(ctx);
        ++s.deletes;
        s.policy.remove(port);
    }
    void step() {
        CHECK(wire.poll());
        if (active) CHECK(policy.poll(wire,++ms));
        CHECK(plr_mpss_glink_poll(&modem) >= 0);
    }
    void pump(unsigned count) { while (count--) step(); }
    void inject(uint32_t kind, const Bytes &body, uint32_t src, uint32_t dst) {
        Bytes frame(32 + ((body.size()+3) & ~size_t(3)));
        uint32_t h[] = {1,kind,Peer,src,0,uint32_t(body.size()),Ap,dst};
        for (unsigned i = 0; i < 8; ++i) Link::put(frame.data()+4*i,h[i]);
        std::memcpy(frame.data()+32,body.data(),body.size());
        CHECK(plr_mpss_glink_send(&modem,other,frame.data(),uint32_t(frame.size())) == PlrMpssGlinkOk);
        step();
    }
    Bytes next(uint32_t type) {
        for (unsigned i = 0; i < 10 && inbound.empty(); ++i) step();
        CHECK(!inbound.empty());
        auto f = inbound.front();
        inbound.pop_front();
        CHECK(f.size() >= 36 && detail::u32(f.data()+4) == type && detail::u32(f.data()+8) == Ap);
        CHECK(detail::u32(f.data()+20) <= f.size()-32);
        return f;
    }
    void start() {
        plr_mpss_glink_init(&host,a.get(),b.get(),nullptr,nullptr);
        plr_mpss_glink_init(&modem,b.get(),a.get(),nullptr,nullptr);
        const PongHooks hooks{this,allow,[](void *,const PongQrtrServer *,bool){},
                              receive,state,0,0,removed};
        CHECK(policy.bind(catalog,plrmcfg::kCount,hashFile));
        if (oemData) CHECK(policy.bindOem(oemData,Tftp::OemBytes));
        CHECK(wire.attach(host,Ap,Peer,hooks,true));
        const PlrMpssGlinkClient callbacks{nullptr,capture};
        other = plr_mpss_glink_channel(&modem,"IPCRTR",17408,10,pool,&callbacks,this,0);
        CHECK(other);
        pump(24);
        next(2);
        Bytes hello(20); hello[0] = 2;
        inject(2,hello,kControl,kControl);
        next(10);
        CHECK(wire.online() && policy.start(wire,Peer,true));
        active = true;
        pump(6);
        for (unsigned i = 0; i < 2; ++i) {
            const auto f = next(4);
            CHECK(detail::u32(f.data()+36) == Tftp::Service && detail::u32(f.data()+40) == (i ? 3u : 1u));
            CHECK(detail::u32(f.data()+44) == Ap && detail::u32(f.data()+48) == Tftp::V1+i);
        }
        // A correctly shaped unsolicited reply cannot bypass the active read policy.
        const uint8_t raw[4] = {0,3,0,1};
        CHECK(wire.send(Tftp::First,Peer,Remote,raw,sizeof raw) == EPERM);
    }
    void resume(uint32_t local) {
        Bytes release(20);
        release[0] = 7;
        Link::put(release.data()+4,Peer);
        Link::put(release.data()+8,Remote);
        inject(7,release,Remote,local);
        ++releases;
    }
    Packet data() {
        const auto f = next(1);
        const auto local = detail::u32(f.data()+12);
        CHECK(detail::u32(f.data()+24) == Peer && detail::u32(f.data()+28) == Remote);
        if (detail::u32(f.data()+16)) {
            if (hold) {
                CHECK(!delayed);
                delayed = local;
            } else resume(local);
        }
        return {local,Remote,Bytes(f.begin()+32,f.begin()+32+detail::u32(f.data()+20))};
    }
    void transfer(unsigned i) {
        const bool oem = i == Tftp::Oem;
        const auto *src = oem ? oemData : files[i].data();
        const auto total = oem ? Tftp::OemBytes : files[i].size();
        const std::vector<std::string> opts{"blksize","7680","tsize","0","wsize","10"};
        hold = oem;
        inject(1,oem ? oemRRQ(opts) : request(i,opts),Remote,i%2?Tftp::V3:Local);
        auto reply = data();
        CHECK(num(reply.data) == 6);
        const uint32_t tid = reply.local;
        size_t reached = 0;
        for (unsigned block = 1; ; ++block) {
            inject(1,ack(block-1),Remote,tid);
            if (hold && wire.qrtr.flow_blocked) {
                CHECK(delayed == tid && inbound.empty() && policy.stats.busy);
                const auto acked = policy.stats.acknowledged;
                const auto busy = policy.stats.busy;
                pump(7);
                CHECK(policy.stats.busy == busy+7 && policy.stats.acknowledged == acked && inbound.empty());
                hold = false;
                resume(delayed);
                delayed = 0;
            }
            reply = data();
            CHECK(reply.local == tid && num(reply.data) == 3 && num(reply.data,2) == block);
            const auto length = reply.data.size() - 4;
            CHECK(length <= 4000 && length <= total-reached);
            CHECK(!std::memcmp(src+reached,reply.data.data()+4,length));
            reached += length;
            if (length < 4000) {
                inject(1,ack(block),Remote,tid);
                break;
            }
        }
        const auto closed = next(6);
        CHECK(detail::u32(closed.data()+40) == tid && reached == total && !delayed && !hold);
    }
    void run() {
        start();
        for (unsigned i = 0; i < plrmcfg::kCount; ++i) transfer(i);
        CHECK(releases && wire.qrtr.flow_resumed == releases && policy.stats.complete == 5);
        CHECK(policy.stats.acknowledged == 309991 && !wire.rejected && !wire.qrtr.unrouted);
        if (oemData) {
            transfer(Tftp::Oem);
            CHECK(wire.qrtr.flow_blocked >= 8 && policy.stats.busy >= 8);
            CHECK(policy.stats.acknowledged == 309991+Tftp::OemBytes && policy.stats.complete == 6);
            CHECK(wire.qrtr.flow_resumed == releases && !wire.rejected && !wire.qrtr.unrouted);
        }
        qrtrBlocked = wire.qrtr.flow_blocked;
        qrtrFiles = policy.stats.complete;
        qrtrBytes = uint32_t(policy.stats.acknowledged);
        auto wrq = request(); wrq[1] = 2;
        inject(1,wrq,Remote,Local);
        auto denial = data();
        CHECK(num(denial.data) == 5 && num(denial.data,2) == 2);
        inject(1,request(),Remote,Local);
        const auto last = data();
        CHECK(num(last.data) == 3);
        Bytes del(20); del[0] = 6;
        Link::put(del.data()+4,Peer);
        Link::put(del.data()+8,Remote);
        inject(6,del,kControl,kControl);
        next(6);
        CHECK(deletes == 1 && policy.stats.aborted == 1);
        CHECK(policy.poll(wire,ms+10000));
        CHECK(inbound.empty());
        CHECK(!wire.broken && !host.dropped && !modem.dropped);
        wire.stop();
        CHECK(!active);
        policy.unbind();
        qrtrGrants = grants;
        qrtrResumes = releases;
    }
};
} // namespace tftp_host
static void integration() {
    static tftp_host::Loop loop{};
    loop.run();
}
