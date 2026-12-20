// SPDX-License-Identifier: BSD-2-Clause-Patent
// C.11 APPS SMMU. Only for the serialized PD owner. An externally acquired
// platform grant is required before the *first* GIC or secure call.
#pragma once
#include "PlrAdspDma.hpp"

namespace plraudio::domain::board {
// C.11 apps-smmu@15000000: one global GIC SPI followed by 112 distinct
// context SPIs, no PMU interrupt. The bank index, not ASID, SID or Linux
// IOMMU group, indexes this list. Never claim the global fault interrupt.
constexpr uint16_t globalIntid=97;
constexpr uint16_t cbIntid[]={
    129,130,131,132,133,134,135,136,137,138,139,140,141,142,143,144,
    145,146,147,148,149,150,213,214,215,216,217,218,219,220,221,222,
    223,224,347,348,349,350,351,352,353,354,355,356,357,358,359,360,
    361,362,363,364,365,366,367,368,369,370,371,372,373,374,375,376,
    377,427,428,429,430,431,432,433,434,435,436,437,438,439,440,441,
    450,451,444,453,739,455,456,457,722,723,724,725,726,727,728,729,
    442,520,521,522,523,524,525,526,527,528,529,530,531,532,533,534
};
constexpr unsigned bankCount=sizeof(cbIntid)/sizeof(cbIntid[0]);
constexpr uint32_t scmIntid=0x3c2+32;
static_assert(bankCount==112);

struct Authority {
    PlrAudioLease receipt;
    uint64_t generation, bootAffinity;
    Assignment lane[2];
    void *ctx;
    // The power/configuration manager must retain the lock and both IRQ
    // reservations through reset. Check ASIDs, CBs, SIDs, slots, global
    // IRQ handler, all DMA masters if requested, TZ permissions and actual
    // platform support for the existing polling SCM transport.
    bool (*exclusive)(void *,const Authority &,bool drained,unsigned global,
                      unsigned rpcIrq,unsigned pcmIrq);
    // Independent current owner for *all* requested pages in this generation.
    // No software update of an SCM target bitmask constitutes this proof.
    bool (*owners)(void *,uint64_t,uint64_t pa,unsigned n,uint64_t &bits);
    // Only a live TZ registration that explicitly covers these two 4K
    // pages and excludes adjacent table pages is usable by the descriptor.
    // Revalidate its handle and the MP_ASSIGN policy before each invocation.
    bool (*shared)(void *,uint64_t,uint64_t descriptor,uint64_t extension);
    // IRQ-safe latch/wake only. The static target must outlive interrupts.
    void (*fault)(void *,uint64_t generation,unsigned bank,unsigned intid,bool masked);
};
struct Interrupts {
    bool (*attach)(unsigned,void (*)(void *),void *,uint32_t &,uint64_t &);
    bool (*mask)(unsigned);
};
struct FaultState {
    uint64_t generation;
    unsigned enabled,tripped,maskFailed;
};

class Gate {
    struct Line { Gate *gate; unsigned lane,intid; };
    Line lines[2]{};
    Authority evidence{};
    Interrupts irq{};
    Sm8750Scm transport{};
    Sm8750ScmOps ops{};
    unsigned enabled{},tripped{},maskFailed{};
    bool spent{};
    bool active() const {
        return !__atomic_load_n(&tripped,__ATOMIC_ACQUIRE) &&
               !__atomic_load_n(&maskFailed,__ATOMIC_ACQUIRE);
    }
    static void trip(void *ctx) {
        const auto &line=*static_cast<Line *>(ctx);
        auto &g=*line.gate;
        const auto &e=g.evidence;
        const unsigned bit=1u<<line.lane;
        const auto previous=__atomic_fetch_or(&g.tripped,bit,__ATOMIC_ACQ_REL);
        const bool masked=g.irq.mask(line.intid);
        if (!masked) __atomic_fetch_or(&g.maskFailed,bit,__ATOMIC_RELEASE);
        if (!(previous&bit) || !masked)
            e.fault(e.ctx,e.generation,e.lane[line.lane].bank,line.intid,masked);
    }
    bool current(bool drained) const {
        const auto &e=evidence;
        return active() && e.exclusive(e.ctx,e,drained,globalIntid,lines[0].intid,lines[1].intid)
               && active();
    }
    bool match(const Permit &p) const {
        return enabled==3 && p.generation==evidence.generation && p.cookie==this &&
               p.scm==&transport &&
               !__builtin_memcmp(&p.reservation,&evidence.receipt,sizeof(p.reservation)) &&
               !__builtin_memcmp(p.route,evidence.lane,sizeof(p.route));
    }
    bool owned(uint64_t &v) const {
        const auto &e=evidence;
        v=0;
        return current(false) && e.owners(e.ctx,e.generation,e.receipt.heap,PlrAudioPdBytes,v) &&
               current(false);
    }
    bool pages(uint64_t a,uint64_t b) const {
        const auto &e=evidence;
        uint64_t bits=0;
        return a==plrAudioRpcBase(&e.receipt)+argsOffset && b==a+page &&
               current(true) && e.owners(e.ctx,e.generation,a,2*page,bits) && bits==hostVms &&
               e.shared(e.ctx,e.generation,a,b) && current(true);
    }
    static bool held(void *ctx,const Permit &p,bool drain) {
        auto &g=*static_cast<Gate *>(ctx);
        return g.match(p) && g.current(drain);
    }
    static bool ownerMap(void *ctx,const Permit &p,uint64_t &v) {
        auto &g=*static_cast<Gate *>(ctx);
        return g.match(p) && g.owned(v);
    }
    static bool shared(void *ctx,const Permit &p,uint64_t a,uint64_t b) {
        auto &g=*static_cast<Gate *>(ctx);
        return g.match(p) && g.pages(a,b);
    }
public:
    Gate()=default;
    Gate(const Gate &)=delete;
    Gate &operator=(const Gate &)=delete;
    FaultState status() const {
        return {evidence.generation,enabled,__atomic_load_n(&tripped,__ATOMIC_ACQUIRE),
                __atomic_load_n(&maskFailed,__ATOMIC_ACQUIRE)};
    }
    // No detach API exists. Use static storage. Disable only the two
    // exclusively owned level lines, never another client's or global SPI.
    bool close(uint64_t generation) {
        if (!generation || generation!=evidence.generation) return false;
        for (unsigned k=0;k<2;++k) {
            const unsigned bit=1u<<k;
            if (!(enabled&bit)) continue;
            if (!irq.mask(lines[k].intid))
                __atomic_fetch_or(&maskFailed,bit,__ATOMIC_RELEASE);
            else enabled&=~bit;
        }
        return !enabled && !__atomic_load_n(&maskFailed,__ATOMIC_ACQUIRE);
    }
    bool open(const PlrAudioLease &trusted,const Authority &proof,const Interrupts &intr,
              const Sm8750ScmOps &controls,Permit &out) {
        out={};
        if (spent || !valid(trusted) || !proof.generation ||
            __builtin_memcmp(&proof.receipt,&trusted,sizeof(trusted)) ||
            !proof.ctx || !proof.exclusive || !proof.owners || !proof.shared || !proof.fault ||
            !intr.attach || !intr.mask || !controls.smc || !controls.now_us || !controls.sleep_us ||
            bool(controls.lock)!=bool(controls.unlock) || bool(controls.wait)!=bool(controls.wake) ||
            proof.lane[0].bank>=bankCount-1 || proof.lane[1].bank>=bankCount-1 ||
            proof.lane[0].bank==proof.lane[1].bank) return false;
#ifdef KERNEL
        if (controls.smc!=Sm8750ScmSmcInstruction) return false;
#endif
        evidence=proof; irq=intr; ops=controls; spent=true;
        Sm8750ScmInit(&transport,&ops);
        for (unsigned k=0;k<2;++k) lines[k]={this,k,cbIntid[proof.lane[k].bank]};
        Permit p{trusted,evidence.generation,{proof.lane[0],proof.lane[1]},this,
                 [](void *ctx,const Permit &,bool drain){
                     return static_cast<Gate *>(ctx)->current(drain);
                 },ownerMap,shared,&transport};
        const auto a=plrAudioRpcBase(&trusted)+argsOffset;
        uint64_t vm=0;
        if (!permitted(trusted,p) || !owned(vm) || vm!=hostVms || !pages(a,a+page)) return false;
        uint32_t queues=0,intid=0;
        Sm8750SmcResult result{};
        if (Sm8750ScmWaitqInfo(&transport,&queues,&intid,&result) || !result.calls ||
            result.x0 || !queues || queues>Sm8750ScmWaitqContexts || intid!=scmIntid)
            return false;
        p.held=held;
        for (unsigned k=0;k<2;++k) {
            uint32_t bits=0; uint64_t route=UINT64_MAX;
            // armcpu_spi_attach enables the line before returning. The
            // callback can run synchronously, including on the first line.
            if (!current(true) || !intr.attach(lines[k].intid,trip,&lines[k],bits,route)) {
                close(evidence.generation);
                return false;
            }
            enabled|=1u<<k;
            if ((bits&0xff07)!=0xa003 || route!=proof.bootAffinity || !current(true)) {
                close(evidence.generation);
                return false;
            }
        }
        if (!permitted(trusted,p) || !owned(vm) || vm!=hostVms || !pages(a,a+page)) {
            close(evidence.generation);
            return false;
        }
        out=p;
        return true;
    }
};
#ifdef KERNEL
extern "C" bool plr_adsp_permit_begin(const PlrAudioLease *,const Authority *);
extern "C" bool plr_adsp_permit_end(uint64_t generation);
extern "C" void plr_adsp_permit_faults(FaultState *);
#endif
}
