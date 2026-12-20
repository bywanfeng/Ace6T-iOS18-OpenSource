// SPDX-License-Identifier: BSD-2-Clause-Patent
// Portable host tests for the production diagnostic and generated poll and
// routing checks. The decoder below hands back a pre-decoded fixture only.
// The --local companion instead runs the pinned codecs and in-memory FIFOs.
#if defined(KERNEL) || defined(NDEBUG)
#error Host assertions required
#endif
#include <cassert>
#include <cstdint>
#include <cstdio>
#include "PlrAudioDiagnostic.hpp"

namespace fixture {
uint64_t now;
struct QcomGlinkChannel {};
struct GprPacket {
    uint32_t size, src_domain, dst_domain, src_port, dst_port;
};
constexpr unsigned GPR_DOMAIN_APPS=3, GPR_DOMAIN_ADSP=2, GPR_PORT_APM=1;
constexpr int GprOk=0, SpfReady=2;
struct Probe { unsigned state=1, port=1; } apm;
struct Link { bool broken=false; } link;
GprPacket decoded{};
int decodeResult;
unsigned accepted;
uint64_t mach_absolute_time() { return now*1000000; }
void absolutetime_to_nanoseconds(uint64_t t,uint64_t *n) { *n=t; }
void IOSleep(unsigned n) { now+=n; }
int gpr_decode(const uint8_t *,uint32_t,GprPacket *p) { *p=decoded; return decodeResult; }
void gpr_spf_receive(Probe *,const uint8_t *,uint32_t) { ++accepted; }

// Extracted from plr_audio.py at test time, without the hardware worker.
#include "checks.inc"

void routing() {
    uint8_t packet[28]{};
    const GprPacket good{28,2,3,1,1};
    auto deliver=[&](GprPacket p) {
        decoded=p;
        gprReceive(nullptr,nullptr,packet,sizeof packet);
    };
    deliver(good);
    assert(accepted==0);
    plrSpfSent=true;
    auto wrong=good;
    wrong.src_port=99; deliver(wrong);
    wrong=good; wrong.dst_port=5; deliver(wrong);
    wrong=good; wrong.src_domain=1; deliver(wrong);
    wrong=good; wrong.dst_domain=1; deliver(wrong);
    wrong=good; wrong.size=24; deliver(wrong);
    decodeResult=-1; deliver(good); decodeResult=0;
    assert(!accepted && plrRouteMismatch==7);
    deliver(good);
    assert(accepted==1);
    plrGprState(nullptr,nullptr,0);
    plrGprState(nullptr,nullptr,1);
    deliver(good);
    assert(plrGprLost && accepted==1);
    assert(plrApmWait(5,[]{return true;})==EPIPE);
    plrGprLost=false;
    link.broken=true;
    assert(plrApmWait(5,[]{return true;})==EPIPE);
    link.broken=false;
    now=0;
    assert(plrApmWait(10,[]{return now==10;})==0 && now==10);
    assert(plrApmWait(10,[]{now+=11;return true;})==ETIMEDOUT && plrApmLate);
}
} // namespace fixture

static void timing() {
    using namespace plraudio;
    Diagnostic d;
    auto observe=[&](unsigned first, unsigned step, unsigned work) {
        d.prepare(0,true,true,true);
        uint64_t ms=0;
        d.wait([&]{return ms;},[&] {
            ms+=work;
            return ms>=first?Up:Pending;
        },[&]{ms+=step;});
        return d.rpc;
    };
    assert(observe(0,5,0)==Up && d.polls==1);
    assert(observe(2995,5,0)==Up && d.waitMs==2995);
    assert(observe(3000,5,0)==Up && d.waitMs==3000 && d.polls==601);
    assert(observe(3001,5,0)==Timeout && d.waitMs==3000);
    assert(observe(3095,3095,0)==Timeout && d.waitMs==3095 && d.polls==1);
    assert(observe(3001,5,3001)==Timeout && d.waitMs==3001);
    assert(observe(1,0,0)==Timeout && d.waitMs==0 && d.polls==600);
    d.prepare(0,true,true,true);
    d.wait([]{return 0;},[]{return Broken;},[]{assert(false);});
    assert(d.result()==EPIPE);
    d.prepare(-6,true,true,false);
    assert(d.result()==-6 && d.rpc==ApmFailed);
    d.prepare(-4,true,true,false);
    assert(d.result()==-4 && d.rpc==ApmFailed);
}
static void heap() {
    using namespace plraudio;
    Diagnostic d;
    d.rpc=Up;
    auto inspect=[&](uint64_t addr,uint64_t bytes,Heap kind,unsigned inside) {
        uint64_t pair[2]={addr,bytes};
        d.inspect(true,true,pair,sizeof pair);
        assert(d.heap==kind && d.dxeWindow==inside && d.result()!=0);
    };
    constexpr uint64_t size=3ULL<<20;
    inspect(0,size,ZeroAddress,0);
    inspect(0xc1f40000ULL,size,Valid,1);
    inspect(0xc1f41000ULL,size,Valid,0);
    inspect(0xbbd40000ULL,size,Valid,1);
    inspect(0xbbd3f000ULL,size,Valid,0);
    inspect(0xbbd40001ULL,size,Unaligned,0);
    inspect(0xc0000000ULL,12ULL<<20,BadSize,0);
    inspect(0xc0000000ULL,size,Valid,1);
    assert(d.pool4m==1 && d.result()==ENOTSUP);
    inspect(0xfff00000ULL,size,NotDma32,0);
    d.inspect(false,false,nullptr,0);
    assert(d.heap==NoMap && !d.dxeWindow);
}
int main() {
    fixture::routing();
    timing();
    heap();
    std::puts("PASS host diagnostic, GPR routing, inclusive deadline, stalled clock and DXE range");
}
