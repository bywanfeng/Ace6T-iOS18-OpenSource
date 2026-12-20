// SPDX-License-Identifier: BSD-2-Clause-Patent
// Test-only PAS receipt shape. PlrMpssClient.cpp instantiates the same code
// against the board's actual Sm8750SmcResult for the arm64e link.
#include "mpss-fixtures.hpp"
#include "PlrModemRuntime.hpp"
#include <thread>
struct Receipt {
    uint32_t fid=0x42000205, arginfo=1, calls=1, status=0;
    uint64_t args[4]={38}, x0=0,x1=0;
};
constexpr uint64_t base=0x100000013ull;
constexpr smem::Observation good{smem::Valid,2,2,0};
static unsigned authenticate(Runtime &r,uint64_t t) {
    Receipt x;
    r.reset();
    const auto epoch=r.generation();
    CHECK(r.auth(epoch,x,t));
    CHECK(!r.powered(t));
    x.args[0]=4;
    CHECK(r.auth(epoch,x,t) && r.powered(t) && !r.ready(t));
    r.observe(good,t);
    CHECK(r.ready(t) && r.status(t)==ENXIO);
    return epoch;
}
struct Wire {
    unsigned attempts;
    uint16_t tx;
    Runtime *runtime;
    int send(uint32_t from,uint32_t node,uint32_t port,const uint8_t *p,uint32_t size) {
        CHECK(from==0x5004 && node==peer && port==12);
        CHECK(runtime->allowed(p,size));
        tx=detail::u16(p+1);
        return ++attempts==1 ? EAGAIN : 0;
    }
    void forget(uint32_t from,uint32_t port,uint16_t id) {
        CHECK(from==0x5004 && port==12 && id==tx);
    }
};
static void testPort(unsigned mode) {
    Runtime r{};
    Wire w{0,0,&r};
    auto gen=authenticate(r,base);
    const Endpoint dpm{peer,9,1}, wda{peer,12,1};
    r.service(0x2f,dpm,true); r.service(0x1a,wda,true);
    const IpaPort board{17,8,13,9};
    Bytes ports(17);
    ports[0]=1;
    put32(ports,1,4); put32(ports,5,17); put32(ports,9,8); put32(ports,13,13);
    auto q=qmi(0,7,0x20,tlv(0x11,ports)), a=qmi(2,7,0x20,ok);
    auto pair=[&](unsigned epoch,IpaPort spec) {
        return r.dpmPair(epoch,dpm,spec,q.data()+32,unsigned(q.size()-32),a.data()+32,unsigned(a.size()-32),base);
    };
    CHECK(!pair(gen-1,board) && !pair(gen,{17,13,8,9}));
    if (mode!=5) CHECK(pair(gen,board));
    std::thread first([&]{for (int i=0;i<100;++i) r.request(base);});
    for (int i=0;i<100;++i) r.request(base);
    first.join();
    CHECK(r.status(base)==EAGAIN);
    r.poll(w,base);
    if (mode==5) {CHECK(!w.attempts && r.status(base)==ENODEV);return;}
    CHECK(w.attempts==1 && r.status(base)==EAGAIN);
    r.poll(w,base+1);
    CHECK(w.attempts==2);
    Bytes payload=ok;
    for (unsigned i=0;i<3;++i)
        append(payload,tlv(uint8_t(0x11+i),{uint8_t(i ? 9 : 2),0,0,0}));
    CHECK(!pair(gen,board) && r.status(base+1)==EAGAIN);
    CHECK(!r.auth(gen-1,Receipt{},base-1) && r.generation()==gen);
    if (mode==8) {
        r.service(0x1a,wda,false);
        r.poll(w,base+2);
        CHECK(r.status(base+2)==ENXIO);
        return;
    }
    if (mode==1) payload[payload.size()-4]=8;
    if (mode==2) append(payload,ok);
    if (mode==3) payload=ok;
    if (mode==4) {r.poll(w,base+5000); CHECK(r.status(base+5000)==ETIMEDOUT);return;}
    if (mode==6) payload=failure;
    if (mode==7) payload.push_back(3);
    auto rsp=qmi(2,w.tx,0x21,payload);
    auto feedWda=[&](uint32_t target) {
        return r.receive(target,12,rsp.data()+32,unsigned(rsp.size()-32),base+2);
    };
    CHECK(!feedWda(peer+1) && r.status(base+2)==EAGAIN);
    CHECK(feedWda(peer) && !feedWda(peer));
    CHECK(r.status(base+2)==(mode==0 ? 0 : mode==1 ? EPROTONOSUPPORT : mode==6 ? EIO : EPROTO));
    if (!mode) {
        r.observe(good,base+10000);
        CHECK(r.ready(base+12000) && r.status(base+12000)==ETIMEDOUT);
        authenticate(r,base+12001);
        r.service(0x2f,dpm,true); r.service(0x1a,wda,true);
        q[33]=a[33]=1;
        CHECK(!r.dpmPair(gen,dpm,board,q.data()+32,27,a.data()+32,14,base-1));
        CHECK(r.dpmPair(r.generation(),dpm,board,q.data()+32,27,a.data()+32,14,base+12001));
        return;
    }
    CHECK(!r.ready(base+12000) && r.status(base+12000)==ENETDOWN);
    r.service(0x1a,wda,false);
    CHECK(r.status(base+3)==ENXIO);
    r.reset();
    CHECK(!feedWda(peer) && r.status(base+3)==ENETDOWN);
}
int main() {
    Runtime r{};
    r.observe(good,base); r.request(base);
    CHECK(!r.ready(base) && !r.powered(base) && r.status(base)==ENETDOWN);
    for (unsigned i=0;i<7;++i) {
        Receipt x;
        switch(i) {
            case 0:x.fid=1;break; case 1:x.arginfo=0;break; case 2:x.args[0]=4;break;
            case 3:x.x0=1;break;case 4:x.x1=1;break;case 5:x.calls=0;break;case 6:x.status=1;break;
        }
        CHECK(!r.auth(r.generation(),x,base) && !r.powered(base));
    }
    for (unsigned i : {0u,1u,3u,10u,130u,0x8fu}) {
        auto gen=authenticate(r,base);
        r.observe({smem::Valid,2,i,0},base);
        CHECK(!r.ready(base) && gen!=r.generation());
    }
    authenticate(r,base);
    r.observe({smem::Valid,2,2,1},base);
    CHECK(!r.ready(base));
    authenticate(r,base);
    r.observe(good,base-1);
    CHECK(!r.powered(base));
    for (unsigned i=0;i<9;++i) testPort(i);
    std::printf("PASS simulated PLR PAS / SMP2P / DPM / WDA, %u checks\n", checks);
}
