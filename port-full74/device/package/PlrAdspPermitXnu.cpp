// SPDX-License-Identifier: BSD-2-Clause-Patent
// Never called by a survey or a boot flag. The external owner must first
// prove every Authority field and retain its context until reset.
#include "Ace6tSmemBus.h"
#include <kern/clock.h>
#include "PlrAdspPermit.hpp"

extern "C" IOReturn armcpu_spi_attach(uint32_t,bool,void (*)(void *),void *,uint32_t *,uint64_t *);
extern "C" IOReturn armcpu_spi_mask(uint32_t,bool);

namespace plraudio::domain::board {
namespace {
Gate gate{};
uint64_t now(void *) {
    uint64_t ns=0;
    absolutetime_to_nanoseconds(mach_absolute_time(),&ns);
    return ns/1000;
}
void sleepUs(void *,uint32_t us) { IOSleep(us/1000+unsigned(us%1000!=0)); }
bool attach(unsigned id,void (*fn)(void *),void *ctx,uint32_t &bits,uint64_t &route) {
    return armcpu_spi_attach(id,false,fn,ctx,&bits,&route)==kIOReturnSuccess;
}
bool mask(unsigned id) { return armcpu_spi_mask(id,true)==kIOReturnSuccess; }
}
extern "C" bool plr_adsp_permit_begin(const PlrAudioLease *trusted,const Authority *evidence) {
    Status s{};
    plr_adsp_dma_status(&s);
    if (!evidence || s.stage!=Stage::Empty || !plr_adsp_dma_matches(trusted)) return false;
    const Sm8750ScmOps ops{nullptr,Sm8750ScmSmcInstruction,now,sleepUs,nullptr,nullptr,nullptr,nullptr};
    Permit p{};
    if (!gate.open(*trusted,*evidence,{attach,mask},ops,p)) return false;
    if (plr_adsp_dma_bind(&p)) {
        if (p.held(p.cookie,p,false)) return true;
        plr_adsp_dma_withdraw(p.generation);
    }
    plr_adsp_dma_status(&s);
    // Pinned contexts still need their fault handlers on any uncertain
    // shutdown. The IRQ callback itself never touches SMMU registers.
    if (s.stage==Stage::Empty || s.stage==Stage::Retired) gate.close(p.generation);
    return false;
}
extern "C" bool plr_adsp_permit_end(uint64_t g) {
    if (!g || gate.status().generation!=g) return false;
    Status s{};
    plr_adsp_dma_status(&s);
    if (g!=s.generation || (s.stage!=Stage::Retired && !plr_adsp_dma_retire(g))) return false;
    return gate.close(g);
}
extern "C" void plr_adsp_permit_faults(FaultState *out) {
    if (out) *out=gate.status();
}
}
