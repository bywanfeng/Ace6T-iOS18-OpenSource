// SPDX-License-Identifier: BSD-2-Clause-Patent
// End-to-end host integration, two memory FIFOs and synthetic sectors only.
#define PLR_RMTFS_TEST_HELPERS_ONLY
#include "test-rmtfs-qmi.cpp"
#include "PlrMpssPong.hpp"
using Owner = plrmpss::PongTransport;
constexpr uint32_t localNode=0, controlPort=0xfffffffe;
struct Ring {
    uint32_t h,t;
    uint8_t data[16384];
    PlrMpssGlinkFifo view(){return {&h,&t,data,sizeof data};}
};
struct Integration {
    Owner transport;
    PlrMpssGlink local,remote;
    Ring a,b;
    PlrMpssGlinkChannel *channel;
    uint8_t pool[plrmpss::Link::kStorage];
    Test base;
    QrtrService<Owner> srv;
    unsigned announcements, replies, connections, removed;
    Bytes reply;
    bool enabled;
    static Integration &getSelf(void *ctx) {return *static_cast<Integration*>(ctx);}
    static bool allow(void *ctx,uint32_t svc,uint32_t local,uint32_t node,uint32_t port_,const void *data,uint32_t n) {
        auto &t=getSelf(ctx); return t.srv.allow(svc,local,node,port_,data,n);
    }
    static void server(void *,const PongQrtrServer *,bool) {}
    static bool rx(void *ctx,uint32_t local,uint32_t node,uint32_t port_,const void *data,uint32_t n) {
        auto &t=getSelf(ctx);
        return t.srv.receive(t.transport.generation,local,node,port_,data,n);
    }
    static void link(void *ctx,bool up) {
        auto &t=getSelf(ctx);
        if(up) ++t.connections;
        else {t.enabled=false; t.srv.shutdown();}
    }
    static void gone(void *ctx,uint32_t p) {
        auto &t=getSelf(ctx);
        ++t.removed; t.srv.remove(p);
    }
    static void receive(void *ctx,PlrMpssGlinkChannel *,const uint8_t *p,uint32_t n) {
        auto &t=getSelf(ctx);
        auto u=plrmpss::detail::u32;
        CHECK(n>=36 && u(p)==1 && u(p+8)==localNode);
        const uint32_t type=u(p+4), bytes=u(p+20);
        CHECK(bytes<=n-32);
        if(type==4) {
            CHECK(u(p+36)==kService && u(p+40)==kInstance && u(p+48)==kPort);
            ++t.announcements;
        } else if(type==1) {
            CHECK(u(p+12)==kPort && u(p+24)==peer && u(p+28)==port);
            t.reply.assign(p+32,p+32+bytes);
            ++t.replies;
        }
    }
    void step() {
        CHECK(transport.poll());
        if(enabled) CHECK(srv.poll(transport.generation)==0);
        CHECK(plr_mpss_glink_poll(&remote)>=0);
    }
    void send(const Bytes &body,unsigned type=1){
        Bytes b;
        for(auto value:{1u,type,peer,type==1?port:controlPort,0u,uint32_t(body.size()),localNode,type==1?kPort:controlPort})
            put(b,value,4);
        append(b,body);
        while (b.size()%4) b.push_back(0);
        CHECK(plr_mpss_glink_send(&remote,channel,b.data(),uint32_t(b.size()))==PlrMpssGlinkOk);
        step();
    }
    uint32_t run(const Bytes &query,unsigned err=0) {
        unsigned old=replies; send(query);
        CHECK(replies==old+1);
        return Test::verify(query,reply,err);
    }
    void test() {
        plr_mpss_glink_init(&local,a.view(),b.view(),nullptr,nullptr);
        plr_mpss_glink_init(&remote,b.view(),a.view(),nullptr,nullptr);
        CHECK(transport.attach(local,localNode,peer,{this,allow,server,rx,link,0,0,gone},true));
        const PlrMpssGlinkClient cb{nullptr,receive};
        channel=plr_mpss_glink_channel(&remote,"IPCRTR",17408,10,pool,&cb,this,0);
        CHECK(channel);
        for(unsigned i=0;i<20;++i)step();
        Bytes hello(20); hello[0]=2;
        send(hello,2);
        CHECK(transport.online() && connections==1);
        base.startService();
        enabled=srv.attach(transport,base.server,transport.generation);
        CHECK(enabled);
        for(unsigned i=0;i<4;++i)step();
        CHECK(announcements==1 && transport.localService(kPort)==14);
        const auto h=run(open1);
        CHECK(h && run(allocate(h,kLeaseBytes))==token);
        run(io(h,0,{{6,token,1}}));
        CHECK(base.window[511]==7);
        ReadReceipt read{};
        CHECK(base.server.readReceipt(peer,port,{base.store.generation,h},0xabcd,read));
        CHECK(base.server.peerConsumed(read) && !base.server.peerConsumed(read));
        std::memset(base.window,0x99,512);
        run(io(h,1,{{1,token,1}}));
        CHECK(base.store.used==1);
        std::memset(base.window,0,512);
        run(io(h,0,{{1,token,1}}));
        CHECK(base.window[0]==0x99 && !std::memcmp(base.base,base.original,sizeof base.base));
        run(io(h,1,{{1,token,1}},1),1);
        CHECK(run(request(5,caller(h)))==1);
        Bytes del;
        put(del,6,4);put(del,peer,4);put(del,port,4);
        send(del,6);
        CHECK(removed==1 && !base.store.openCount);
        run(request(2,caller(h)),1);
        CHECK(run(open1)!=h);
        Bytes bye(20); bye[0]=3;
        send(bye,3);
        CHECK(!base.store.pool && !base.pool[0] && !base.server.bound() && !enabled);
        CHECK(!transport.denied && !transport.rejected);
    }
};
int main(){
    static Integration t{};
    t.test();
    std::printf("PASS %u assertions, %u QMI replies over GLINK + Pong QRTR RAM peer\n",checks,t.replies);
}
