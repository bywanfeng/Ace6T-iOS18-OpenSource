// SPDX-License-Identifier: BSD-2-Clause-Patent
// RAM only. Runs production Pair, ArmSmmu4K and SCM wrappers. This is not
// evidence of DMA, a secure-world reply, a hardware IRQ or speaker output.
#if defined(KERNEL) || defined(NDEBUG)
#error This is a host-only test with assertions.
#endif
#include <cassert>
#include <new>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <initializer_list>
#include "PlrAdspDma.hpp"
using namespace plraudio;
using namespace plraudio::domain;
namespace {
constexpr uint64_t pool=0xbd004000;
constexpr unsigned cb(unsigned bank){ return (bank+16)*page; }
struct Rig {
    uint32_t regs[mapBytes/4];
    alignas(16384) uint8_t ram[mappedBytes];
    Permit p;
    Resources r;
    Sm8750Scm scm;
    Sm8750ScmOps ops;
    uint64_t vm;
    unsigned writes,failAt,requests,corrupt,failScm,cleaned,wrong;
    bool drained,exclusive,allow,stall,late;
    uint32_t &reg(size_t n){assert(n<mapBytes && !(n&3)); return regs[n/4];}
    static Rig *rig;
    static bool lease(void *c,const Permit &permit,bool drained){
        auto *h=static_cast<Rig *>(c);
        return h==rig && permit.generation==h->p.generation && h->exclusive && (!drained || h->drained);
    }
    static int smc(void *cookie,uint64_t x[8]){
        Rig &h=*static_cast<Rig *>(cookie);
        assert(&h==rig && h.drained && h.exclusive && h.allow);
        if (x[0]==SM8750_SCM_IS_CALL_AVAIL) {
            assert(x[2]==0x02000c16);
            x[0]=0;x[1]=1;return 0;
        }
        assert(x[0]==0x42000c16 && x[1]==0x1117);
        const uint64_t at=pool+argsOffset;
        assert(x[2]==at+64 && x[3]==16 && x[4]==at && x[5]==at+page);
        const bool give=h.vm==hostVms;
        uint8_t expected[2*page]{};
        auto put=[&](unsigned pos,uint64_t value,unsigned n){std::memcpy(expected+pos,&value,n);};
        put(0,give?3:22,4); if (!give) put(4,37,4);
        put(64,h.p.reservation.heap,8); put(72,PlrAudioPdBytes,8);
        put(128,give?22:3,4); put(132,7,4);
        if (give){put(152,37,4);put(156,7,4);}
        put(page,give?4:8,8);put(page+8,at+128,8);put(page+16,give?48:24,8);
        assert(!std::memcmp(h.ram+argsOffset,expected,sizeof(expected)));
        assert(h.cleaned>=3);
        ++h.requests;
        x[0]=0;
        x[1]=h.requests==h.failScm?1:0;
        if (!x[1] && !h.late) h.vm=give?audioVms:hostVms;
        return 0;
    }
    void init(bool exids=false){
        assert(!owner);
        rig=this;
        std::memset(this,0,sizeof(*this));
        p.reservation={PLR_AUDIO_TAG,55,88,0xbc000000,pool-3*page,PlrAudioPdBytes,PlrAudioPoolBytes,12,12,31,0};
        p.reservation.crc=plrAudioCrc(&p.reservation);
        p.generation=45;
        p.route[0]={9,19,{0,1,3,4},0x40200000};
        p.route[1]={10,21,{5,6,7,8},pcmIova};
        p.cookie=this;p.scm=&scm;
        drained=exclusive=allow=true;
        vm=hostVms;wrong=UINT32_MAX;
        p.held=lease;
        p.owners=[](void *q,const Permit &permit,uint64_t &v){
            v=static_cast<Rig *>(q)->vm;return lease(q,permit,false);
        };
        p.scmPages=[](void *q,const Permit &permit,uint64_t a,uint64_t b){
            return lease(q,permit,true) && rig->allow && a==pool+argsOffset && b==a+page;
        };
        ops.cookie=this;ops.smc=smc;
        ops.now_us=[](void *q)->uint64_t{return static_cast<Rig *>(q)->requests;};
        ops.sleep_us=[](void *,uint32_t){std::abort();};
        Sm8750ScmInit(&scm,&ops);
        r.cpu=ram;
        r.physical=[](const void *ptr)->uint64_t{
            const auto off=uintptr_t(ptr)-uintptr_t(rig->ram); assert(off<mappedBytes);
            return pool+off+(off/page==rig->wrong?page:0);
        };
        r.clean=[](const void *ptr,size_t n){
            const auto off=uintptr_t(ptr)-uintptr_t(rig->ram);
            assert(n && off<=mappedBytes-n);++rig->cleaned;
            if (rig->corrupt && off==0) rig->ram[rpcBytes]^=1;
        };
        r.invalidate=[](const void *,size_t){std::abort();};
        r.io={this,mapBytes,
            [](void *q,size_t at,uint32_t *v){assert(q==rig); *v=rig->reg(at); return 0;},
            [](void *q,size_t at,uint64_t *v){
                assert(q==rig && !(at&7)); std::memcpy(v,&rig->reg(at),8);return 0;
            },
            [](void *q,size_t at,uint32_t v){
                assert(q==rig && rig->drained && rig->exclusive && rig->vm==audioVms);
                assert(at>=0x800);
                if (++rig->writes==rig->failAt) return 1;
                if ((at&4095)==0x58 && at>=cb(0)) rig->reg(at)&=~v;
                else rig->reg(at)=v;
                return 0;
            },
            [](void *q,size_t at,uint64_t v){
                assert(q==rig && rig->drained && rig->exclusive && at>=cb(0) && !(at&7));
                if (++rig->writes==rig->failAt) return 1;
                std::memcpy(&rig->reg(at),&v,8); return 0;
            },
            [](void *q){assert(q==rig);__atomic_thread_fence(__ATOMIC_SEQ_CST);return 0;}};
        reg(0)=0x406|(exids?8:0);
        reg(0x20)=(1u<<30)|(1u<<27)|(13u<<9)|(exids?256u:0)|16u;
        reg(0x24)=(3u<<28)|(2u<<16)|12;
        reg(0x28)=0x1222;
        for (unsigned i=0;i<16;++i) reg(0xc00+4*i)=2u<<16;
    }
    bool start(Pair &m){return m.install(p.reservation,p,r);}
};
Rig *Rig::rig;
Rig &h=*new(std::aligned_alloc(alignof(Rig),sizeof(Rig))) Rig{};
unsigned flow(bool ex){
    h.init(ex);
    Pair m{};
    RpcGrant g{};
    assert(!acquireRpc(h.p.reservation,g));
    assert(h.start(m) && owner && h.vm==audioVms && h.requests==1);
    const unsigned writes=h.writes;
    assert(!h.start(m));
    assert(m.status().stage==Stage::Published && m.status().programmed==3 && m.status().attached==3);
    assert(acquireRpc(h.p.reservation,g) && g.current(g) && g.base==h.ram && g.generation==45);
    auto bad=h.p.reservation; ++bad.rawCount; ++bad.finalCount; bad.crc=plrAudioCrc(&bad);
    RpcGrant fake{};
    assert(!acquireRpc(bad,fake));
    auto stale=g; ++stale.generation;
    assert(!g.current(stale));
    Pcm pcm{};
    assert(m.pcm(45,pcm) && pcm.physical==pool+PlrAudioPcmOffset && pcm.device==0x118000000ULL);
    assert(pcm.cpu==h.ram+PlrAudioPcmOffset && pcm.bytes==3*page && pcm.key==88 && pcm.epoch==55);
    assert(m.flush(45,pcm.cpu+2*page,2880) && !m.flush(45,pcm.cpu+pcm.bytes-8,9));
    assert(!m.flush(45,h.ram,64) && !m.flush(44,pcm.cpu,8) && !m.flush(45,pcm.cpu,0));
    for (unsigned d=0;d<2;++d) for (unsigned i=0;i<4;++i) {
        unsigned idx=4*h.p.route[d].slot[i];
        assert(h.reg(0x800+idx)==(sid[d][i]|(ex?0:1u<<31)));
        assert(h.reg(0xc00+idx)==(h.p.route[d].bank|(ex?1024u:0)));
    }
    assert(!m.withdraw(44) && !m.retire(44) && owner);
    h.drained=false;
    assert(m.withdraw(45) && !owner && !g.current(g) && !m.pcm(45,pcm));
    assert(!m.retire(45) && m.status().stage==Stage::Withdrawn && h.writes==writes && h.vm==audioVms);
    h.drained=true;
    assert(m.retire(45) && !owner && h.vm==hostVms && h.requests==2 && !m.retire(45));
    assert(!h.reg(cb(9)) && !h.reg(cb(10)));
    for (unsigned d=0;d<2;++d) for (unsigned id:h.p.route[d].slot)
        assert(h.reg(0xc00+4*id)==((2u<<16)|(ex?1024:0)));
    return writes;
}
void failures(bool ex,unsigned n) {
    for (unsigned i=1;i<=n;++i) {
        h.init(ex);h.failAt=i;Pair m{};
        assert(!h.start(m) && !owner);
        const auto s=m.status();
        assert(s.stage==Stage::Isolated || s.stage==Stage::Retired);
        assert(s.stage==Stage::Isolated ? h.vm==audioVms : h.vm==hostVms);
    }
    for (unsigned i=0;i<mappedBytes/page;++i) {
        h.init(ex); h.wrong=i; Pair m{};
        assert(!h.start(m) && !owner && !h.cleaned && !h.writes && !h.requests);
    }
    for (unsigned i=0;i<12;++i) {
        h.init(ex); Pair m{};
        switch(i){
        case 0:h.exclusive=false;break;
        case 1:h.drained=false;break;
        case 2:h.vm=audioVms;break;
        case 3:h.allow=false;break;
        case 4:h.p.route[0].asid=21;break;
        case 5:h.p.route[0].slot[0]=8;break;
        case 6:h.p.route[0].iova=0x403ff000;break;
        case 7:h.p.route[1].iova=0;break;
        case 8:h.reg(0x48)=2;break;
        case 9:h.reg(cb(10)+0x58)=2;break;
        case 10:h.reg(cb(9))=1;break;
        case 11:h.corrupt=1;break;
        }
        assert(!h.start(m) && !owner && !h.writes && !h.requests && h.scm.requests==0);
    }
    for (unsigned i=0;i<7;++i) {
        h.init(ex);Pair m{};
        if (i==0) h.late=true;
        if (i==1) h.failScm=1;
        if (i<2) {assert(!h.start(m) && !owner && !h.writes && m.status().stage==Stage::Isolated);continue;}
        assert(h.start(m));
        if (i==2) h.failScm=2;
        if (i==3) h.reg(cb(9)+0x7f4)=1;
        if (i==4) h.reg(0xc00+4*h.p.route[0].slot[0])^=1;
        if (i==5) h.reg(cb(9)+0x20)^=4096;
        if (i==6) h.exclusive=false;
        Pcm v{};
        if (i>=4) assert(!m.pcm(45,v) && !owner && !v.cpu);
        assert(!m.retire(45) && !owner && h.vm==audioVms);
        assert(m.status().stage==(i==6?Stage::Withdrawn:Stage::Isolated));
    }
}
void afterPublish(bool ex) {
    // Reuse the same RAM, epoch, key, and addresses after normal retirement
    // in separate test storage. A callback must still match the generation.
    h.init(ex);
    Pair prior{};
    RpcGrant old{};
    assert(h.start(prior) && acquireRpc(h.p.reservation,old));
    const auto *expired=owner;
    assert(prior.retire(45));
    h.init(ex);
    ++h.p.generation;
    Pair fresh{};
    assert(h.start(fresh));
    RpcGrant current{};
    assert(acquireRpc(h.p.reservation,current));
    auto *published=owner;
    assert(!old.current(old) && !prior.withdraw(45) && !prior.retire(45));
    assert(!expired->routes(expired->cookie,45,sid[0],4));
    assert(!expired->translate(expired->cookie,45,old.base,old.iova&UINT32_MAX,old.physical));
    assert(!expired->ownsHeap(expired->cookie,45,old.heap,PlrAudioPdBytes,22,37));
    assert(current.current(current) && owner==published && fresh.retire(46));

    // Flip exactly one executable permission or physical-address bit in
    // each leaf with the route live. Neither view may be returned.
    for (unsigned k=0;k<198;++k) {
        h.init(ex); Pair m{};
        assert(h.start(m));
        const bool pcm=k>=195;
        unsigned off=(pcm?PlrAudioPcmOffset+pcmBytes:rpcBytes)+2*page+8*(pcm?k-195:k);
        h.ram[off+(k&1?6:1)]^=k&1?64:16;
        RpcGrant grant{};
        Pcm out{};
        if (pcm) assert(!m.pcm(45,out) && !out.cpu);
        else assert(!acquireRpc(h.p.reservation,grant) && !grant.base);
        assert(!owner && m.status().error==Error::Map);
        h.drained=false; assert(!m.retire(45));
        h.drained=true; assert(m.retire(45));
    }
    h.init(ex);
    Pair lost{};
    assert(h.start(lost));
    h.vm|=hostVms;
    Pcm out{};
    assert(!lost.pcm(45,out) && !owner && !out.cpu);
    h.exclusive=false;
    auto before=h.writes;
    assert(!lost.retire(45) && h.requests==1 && before==h.writes);
}
}
int main(){
    for (bool ex:{false,true}) {
        unsigned writes=flow(ex); failures(ex,writes); afterPublish(ex);
        std::printf("PASS RAM only EXIDS=%u RPC=195 PCM=3 SID=8 checked-pages=208 bad-PA=208 denied=12 assign/teardown=7 injected-write-failures=%u stale-reuse=1 live-leaf-drift=198 VM-drift=1\n",unsigned(ex),writes);
    }
}
