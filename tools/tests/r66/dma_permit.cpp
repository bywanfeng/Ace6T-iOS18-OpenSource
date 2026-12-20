// SPDX-License-Identifier: BSD-2-Clause-Patent
// RAM fixtures only. Never call a physical GIC, SCM, QTEE or SMMU.
#if defined(KERNEL) || defined(NDEBUG)
#error host only with assertions
#endif
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include "PlrAdspPermit.hpp"
using namespace plraudio::domain;
using namespace plraudio::domain::board;
namespace {
struct Sim {
    Gate gate{};
    Authority e{};
    Sm8750ScmOps ops{};
    Interrupts intr{};
    Permit p{};
    unsigned mode{},calls{},attaches{},masks{},events{};
    void (*handlers[2])(void *){};
    void *ctx[2]{};
    static Sim *self;
    static void fire(unsigned k) {
        assert(k<2 && self->handlers[k] && self->ctx[k]);
        self->handlers[k](self->ctx[k]);
    }
    explicit Sim(unsigned test) {
        self=this;
        mode=test;
        e.generation=56;
        e.bootAffinity=0x201;
        auto &l=e.receipt;
        l={PLR_AUDIO_TAG,7,8,0xbc000000,0xbd001000,PlrAudioPdBytes,PlrAudioPoolBytes,7,7,31,0};
        l.crc=plrAudioCrc(&l);
        e.lane[0]={84,84,{1,2,3,4},0xe0000000};
        e.lane[1]={96,96,{5,6,7,8},pcmIova};
        e.ctx=this;
        e.exclusive=[](void *c,const Authority &a,bool drain,unsigned global,unsigned rpc,unsigned pcm){
            assert(c==self && global==97 && rpc==739 && pcm==442);
            return a.generation==self->e.generation && !(self->mode==1 && drain);
        };
        e.owners=[](void *c,uint64_t gen,uint64_t pa,unsigned n,uint64_t &bits){
            assert(c==self && gen==self->e.generation);
            const auto &l=self->e.receipt;
            if(n==PlrAudioPdBytes) assert(pa==l.heap);
            else assert(n==8192 && pa==plrAudioRpcBase(&l)+argsOffset);
            bits=self->mode==2 && n==8192 ? audioVms : hostVms;
            return self->mode!=3;
        };
        e.shared=[](void *c,uint64_t gen,uint64_t a,uint64_t b){
            assert(c==self && gen==self->e.generation && a+4096==b);
            return self->mode!=4;
        };
        e.fault=[](void *c,uint64_t gen,unsigned bank,unsigned irq,bool masked) {
            assert(c==self && gen==56 && (bank==84 || bank==96) && cbIntid[bank]==irq);
            assert(masked==(self->mode!=12));
            ++self->events;
        };
        ops.cookie=this;
        ops.smc=[](void *c,uint64_t regs[8]) {
            assert(c==self && regs[0]==SM8750_SCM_WAITQ_GET_INFO && !regs[1]);
            ++self->calls;
            regs[0]=self->mode==5?uint64_t(-1):0;
            regs[1]=self->mode==6?35:8;
            regs[2]=self->mode==7?993:994;
            return 0;
        };
        ops.now_us=[](void *ctx)->uint64_t { assert(ctx==self);return self->calls; };
        ops.sleep_us=[](void *,uint32_t){std::abort();};
        intr.attach=[](unsigned id,void (*fn)(void *),void *ctx,uint32_t &bits,uint64_t &route){
            auto &h=*self;
            const unsigned i=h.attaches++;
            assert(i<2 && id==cbIntid[h.e.lane[i].bank] && fn && ctx);
            if (i==1 && h.mode==8) return false;
            h.handlers[i]=fn; h.ctx[i]=ctx;
            if (h.mode==9 && i==0) fire(i);
            bits=h.mode==10 ? 0xa007 : 0xa003;
            route=h.mode==11 ? 0x200 : h.e.bootAffinity;
            return true;
        };
        intr.mask=[](unsigned id){
            assert(id==739 || id==442);
            ++self->masks;
            return self->mode!=12;
        };
    }
    bool start(){return gate.open(e.receipt,e,intr,ops,p);}
};
Sim *Sim::self;
}
int main(int argc,char **argv) {
    assert(argc==113);
    for (unsigned i=0;i<bankCount;++i) assert(cbIntid[i]==std::strtoul(argv[i+1],nullptr,10));
    for (unsigned mode=1;mode<=11;++mode) {
        Sim h(mode);
        assert(!h.start() && !h.p.cookie && !h.gate.status().enabled);
        if (mode<5) assert(!h.calls && !h.attaches);
        if (mode<8) assert(!h.masks && !h.attaches);
        if (mode==8) assert(h.attaches==2 && h.masks==1);
        if (mode==9) assert(h.events==1 && h.gate.status().tripped==1);
        if (mode>=10) assert(h.attaches==1 && h.masks==1);
    }
    for (unsigned mode=12;mode<=13;++mode) {
        Sim h(mode);
        assert(h.start() && h.p.scm!=nullptr);
        const auto was=h.p;
        assert(permitted(h.e.receipt,was));
        auto before=was;
        ++before.generation;
        assert(!permitted(h.e.receipt,before));
        before=was; ++before.route[0].slot[0];
        assert(!permitted(h.e.receipt,before));
        assert(!h.gate.close(55) && !h.masks);
        assert(!h.start() && permitted(h.e.receipt,was));
        Sim::fire(1);
        assert(!permitted(h.e.receipt,was) && h.events==1 && h.masks==1);
        assert(h.gate.status().tripped==2 && h.gate.status().maskFailed==(mode==12?2u:0u));
        Sim::fire(0);
        assert(h.gate.status().tripped==3 && h.events==2);
        assert(h.gate.close(56)==(mode!=12));
    }
    puts("PASS RAM only: 112 C.11 CB interrupts, 11 preflight and partial-attach failures, 2 live faults/mask results, stale generations");
}
