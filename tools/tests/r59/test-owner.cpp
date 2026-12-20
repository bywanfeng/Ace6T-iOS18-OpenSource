// SPDX-License-Identifier: BSD-2-Clause-Patent
// End-to-end RAM peer for the same owner compiled by owner-link.cpp.
#include "mpss-fixtures.hpp"
#include "PlrMpssOwner.hpp"
#include <deque>
#include <CommonCrypto/CommonDigest.h>
#include <cstring>
#include <algorithm>
using detail::u16;
using detail::u32;
using D=Qmux::Disposition;
static constexpr uint32_t nas=service+1, dms=service+2, dpm=service+3, wda=service+4;
struct Ring {
    uint32_t head,tail;
    uint8_t bytes[16384];
    PlrMpssGlinkFifo fifo() {return {&head,&tail,bytes,sizeof bytes};}
};
struct Rig {
    Ring a,b;
    Runtime runtime;
    Owner owner;
    PlrMpssGlink local,remote;
    uint8_t pool[Link::kStorage];
    PlrMpssGlinkChannel *other;
    uint64_t now;
    std::deque<Bytes> sent;
    Qmux mux;
    plrrmtfs::Store store;
    plrrmtfs::QmiServer server;
    uint8_t dirty[1024], synthetic[2048];
    alignas(4096) uint8_t window[plrrmtfs::kLeaseBytes];
    Bytes files;
    static bool hash(const uint8_t *p,size_t n,uint8_t *dst) {
        return n<=UINT32_MAX && CC_SHA256(p,CC_LONG(n),dst)==dst;
    }
    void bindFiles() {
        namespace fs=plrrmtfs;
        files.resize(309991+Tftp::OemBytes);
        CHECK(std::fread(files.data(),1,files.size(),stdin)==files.size() && std::fgetc(stdin)==EOF);
        CHECK(owner.bindCatalog(files.data(),309991,hash));
        CHECK(owner.bindOem(files.data()+309991,Tftp::OemBytes));
        CHECK(fs::start(store,peer,fs::Slot::A,dirty,sizeof dirty,2)==fs::Status::Ok);
        CHECK(fs::provide(store,fs::Slot::Shared,fs::text("modemst1"),synthetic,sizeof synthetic,sizeof synthetic)==fs::Status::Ok);
        CHECK(server.bind(store,{window,0xffc00000u,sizeof window,peer,store.generation,fs::Dedicated|
            fs::SharedWithPeer|fs::Coherent|fs::Sanitized|fs::ServeRead|fs::ServeWrite})==fs::Status::Ok);
    }
    void checkFiles() {
        auto f=take(4), r=take(4);
        CHECK(u32(f.data()+36)==4096 && u32(r.data()+36)==14);
        const char path[]="/boot/modem_fs1";
        auto open=qmi(0,73,1,tlv(1,Bytes(path,path+sizeof(path)-1)));
        put32(open,12,0x781);put32(open,28,plrrmtfs::kPort);inject(open);
        auto replyOpen=take(1);
        CHECK(replyOpen.size()>=53 && u32(replyOpen.data()+12)==plrrmtfs::kPort);
        CHECK(u32(replyOpen.data()+42)==0 && u32(replyOpen.data()+49)>0);
        Bytes rrq{0,1};
        rrq.insert(rrq.end(),Tftp::OemPath,Tftp::OemPath+sizeof(Tftp::OemPath));
        append(rrq,{'o','c','t','e','t',0});
        inject(packet(1,rrq,peer,0x782,Tftp::V1));
        auto block=take(1);
        CHECK(u32(block.data()+20)==516 && block[32]==0 && block[33]==3 && block[35]==1);
        CHECK(std::equal(files.begin()+309991,files.begin()+309991+512,block.begin()+36));
        inject(control(6,0,0,0x781));
        CHECK(!store.openCount);
        // Leave an OEM read pending while the control channels are used.
    }
    Qmux::Reply reply;
    Qmux::Completion result;
    static void capture(void *ctx,PlrMpssGlinkChannel *,const uint8_t *data,uint32_t n) {
        static_cast<Rig *>(ctx)->sent.emplace_back(data,data+n);
    }
    void step() {
        CHECK(owner.poll(++now));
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
        const auto clock=[](const void *ctx) { return *static_cast<const uint64_t *>(ctx); };
        now=0x10000001full;
        const smem::Observation ready{smem::Valid,2,2,0};
        plr_mpss_glink_init(&local,a.fifo(),b.fifo(),nullptr,nullptr);
        plr_mpss_glink_init(&remote,b.fifo(),a.fifo(),nullptr,nullptr);
        runtime.observe(ready,now);
        CHECK(!owner.attach(runtime,local,ap,peer,now,nullptr,true,clock,&now));
        struct {unsigned fid,arginfo,calls,status,args[4],x0,x1;} r{0x42000205,1,1,0,{38},0,0};
        const auto gen=runtime.generation();
        CHECK(runtime.auth(gen,r,now));
        r.args[0]=4;CHECK(runtime.auth(gen,r,now));
        CHECK(!owner.attach(runtime,local,ap,peer,now,nullptr,false,clock,&now) && !a.head && !b.head);
        CHECK(!owner.attach(runtime,local,ap,peer,now,nullptr,true)); // no trusted clock
        CHECK(owner.attach(runtime,local,ap,peer,now,files.empty()?nullptr:&server,true,clock,&now));
        const PlrMpssGlinkClient callbacks{nullptr,capture};
        other=plr_mpss_glink_channel(&remote,"IPCRTR",17408,10,pool,&callbacks,this,0);
        CHECK(other);
        for (unsigned i=0;i<16;++i) step();
        take(2);
        CHECK(!owner.request(Query::Card,10) && !owner.bindHost(mux));
        inject(control(2));take(10);
        for(unsigned i=0;i<32;++i) inject(control(4,0x100+i,1,0x6000+i));
        inject(control(4));
        inject(control(4,3,1,nas));inject(control(4,2,1,dms));
        inject(control(4,0x2f,1,dpm));inject(control(4,0x1a,1,wda));
        if (!files.empty()) checkFiles();
        CHECK(!owner.request(Query::Device,100) && !owner.bindHost(mux));
        runtime.observe(ready,now);
        step();
        CHECK(owner.bindHost(mux));
        CHECK(sent.empty());
    }
    D host(const Bytes &q,unsigned channel=0) {
        return mux.submit(channel,q.data(),q.size(),100,reply);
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
    void run() {
        setup();
        const auto uim=alloc(11), dev=alloc(2), net=alloc(3);
        CHECK(host(query(2,dev,0x2e,13))==D::Denied);
        CHECK(host(query(11,uim,0x47,41),1)==D::Denied);
        CHECK(host(query(11,uim,0x47,41))==D::Queued);
        CHECK(host(query(11,uim,0x2f,42))==D::Queued);
        CHECK(host(query(2,dev,0x25,43))==D::Queued);
        CHECK(host(query(3,net,0x24,44))==D::Queued);
        step();
        checkQuery(client,service,0x47,1);checkQuery(client,service,0x2f,2);
        checkQuery(0x5002,dms,0x25,3);checkQuery(0x5003,nas,0x24,4);
        auto bad=report(0x2f,cards({emptyCard}),2);
        bad.pop_back();
        inject(bad);
        CHECK(!mux.take(Query::Card,result));
        inject(report(0x2f,cards({card(7)}),2));
        CHECK(mux.take(Query::Card,result) && result.cards.ready==1 && result.transaction==42);
        CHECK(!mux.take(Query::Card,result));
        inject(report(0x47,onlyTwo,1));
        CHECK(mux.take(Query::Slot,result) && result.slots.present==2 && result.transaction==41);
        auto ids=qmi(2,3,0x25,failure);
        put32(ids,12,dms);put32(ids,28,0x5002);
        inject(ids);
        CHECK(mux.take(Query::Device,result) && result.outcome==Outcome::Failure && !result.identifierField);
        Bytes v=tlv(1,{0,2,2,0,1,8});append(v,ok);
        auto netRsp=qmi(2,4,0x24,v);put32(netRsp,12,nas);put32(netRsp,28,0x5003);
        inject(netRsp);
        CHECK(mux.take(Query::Serving,result) && result.network.valid && !result.network.registration);
        CHECK(host(query(11,uim,0x2f,45))==D::Queued);step();
        checkQuery(client,service,0x2f,5);
        now+=100;step();
        CHECK(mux.take(Query::Card,result) && result.outcome==Outcome::Timeout);
        inject(report(0x2f,cards({card(7)}),5));
        CHECK(!owner.observations().uim.cards.ready);
        CHECK(host(query(11,uim,0x2f,46))==D::Queued);step();
        checkQuery(client,service,0x2f,6);
        inject(report(0x32,cards({emptyCard})));
        CHECK(mux.take(Query::Card,result) && result.outcome==Outcome::Indication);
        inject(report(0x2f,cards({card(7)}),6));
        CHECK(owner.observations().uim.cards.absent==1);
        // A DPM OPEN pair seen by the IPA owner allows a WDA GET only.
        Bytes ports(17);ports[0]=1;
        put32(ports,1,4);put32(ports,5,14);put32(ports,9,10);put32(ports,13,11);
        auto open=qmi(0,8,0x20,tlv(0x11,ports)), ack=qmi(2,8,0x20,ok);
        CHECK(runtime.dpmPair(runtime.generation(),{peer,dpm,1},{14,10,11,9},
            open.data()+32,27,ack.data()+32,14,now));
        runtime.request(now);step();
        const auto get=take(1);
        CHECK(u32(get.data()+12)==0x5004 && u32(get.data()+28)==wda && u16(get.data()+35)==0x21);
        CHECK(u32(get.data()+20)==18 && u32(get.data()+46)==14);
        auto wdaResult=ok;
        append(wdaResult,tlv(0x11,{2,0,0,0}));append(wdaResult,tlv(0x12,{9,0,0,0}));
        append(wdaResult,tlv(0x13,{9,0,0,0}));
        auto a1=qmi(2,u16(get.data()+33),0x21,wdaResult);
        put32(a1,12,wda);put32(a1,28,0x5004);inject(a1);
        CHECK(runtime.status(now)==0);
        inject(control(5,0x1a,1,wda));
        CHECK(runtime.status(now)!=0);
        inject(control(6));
        CHECK(host(query(11,uim,0x2f,47))==D::Offline && !owner.observations().uim.slots.present);
        inject(control(4));
        CHECK(owner.bindHost(mux));
        CHECK(host(query(11,uim,0x2f,48))==D::Denied);
        CHECK(alloc(11)!=uim);
        runtime.observe({smem::Valid,2,3,0},now);
        CHECK(!owner.poll(++now) && sent.empty() && !runtime.powered(now));
        CHECK(!owner.bindHost(mux) && host(query(3,net,0x24,49))==D::Offline);
        CHECK(!owner.request(Query::Card,200));
        owner.stop();
        CHECK(!server.bound() && !store.pool);
    }
};
int main(int argc,char **argv) {
    static Rig test{};
    if (argc==2 && !std::strcmp(argv[1],"--catalog")) test.bindFiles();
    else CHECK(argc==1);
    test.run();
    std::printf("PASS QMUX + PLR110 owner + Pong QRTR + GLINK simulated peer, %u checks, %zu owner bytes\n",
        checks,sizeof(Owner));
}
