// SPDX-License-Identifier: BSD-2-Clause-Patent
// Private XNU entry points. No userspace provider or boot argument can
// initiate an assignment. This boot's EFI pages are never returned to VM.
#include "Ace6tSmemBus.h"
#include <mach/vm_param.h>
#include "PlrAdspDma.hpp"
#include "ArmSmmu4KMmio.h"

extern "C" vm_offset_t ml_vtophys(vm_offset_t);
extern "C" boolean_t pmap_valid_page(ppnum_t);

namespace plraudio::domain {
const Binding *owner;
namespace {
static Pair pair{};
static PlrAudioLease reservation;
static unsigned receipt;
static IOMemoryMap *pages,*regs;
static ArmSmmu4KMmio mmio;
static uint64_t physical(const void *p) {
    return ml_vtophys(reinterpret_cast<vm_offset_t>(p));
}
static void cache(const void *p,size_t bytes,bool drop) {
    // CTR_EL0.DminLine is log2(words). Never invalidate outside owned
    // pages. Input/output descriptors have disjoint ownership on reply.
    uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0":"=r"(ctr));
    const size_t step=4ull<<((ctr>>16)&15);
    const auto begin=uintptr_t(p),end=begin+bytes;
    __asm__ volatile("dsb sy" ::: "memory");
    for (auto at=begin&~(step-1);at<end;at+=step) {
        if (drop) __asm__ volatile("dc ivac, %0"::"r"(at):"memory");
        else __asm__ volatile("dc cvac, %0"::"r"(at):"memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}
static void clean(const void *p,size_t n) { cache(p,n,false); }
static void invalidate(const void *p,size_t n) { cache(p,n,true); }
static void closeMaps() {
    mmio={};
    OSSafeReleaseNULL(regs);
    OSSafeReleaseNULL(pages);
}
static IOMemoryMap *openMap(uint64_t pa,unsigned n,IOOptionBits policy) {
    auto *descriptor=IODeviceMemory::withRange(pa,n);
    auto *m=descriptor?descriptor->map(kIOMapAnywhere|policy):nullptr;
    OSSafeReleaseNULL(descriptor);
    if (!m) return nullptr;
    const auto va=m->getVirtualAddress();
    if (!va || va>UINTPTR_MAX-n || m->getLength()!=n || (va&(page-1))) {
        m->release();
        return nullptr;
    }
    for (unsigned off=0;off<n;off+=page)
        if (ml_vtophys(va+off)!=pa+off) {
            m->release();
            return nullptr;
        }
    return m;
}
}
extern "C" void plr_adsp_dma_boot(const PlrAudioLease *l) {
    // plr_audio_boot is the only producer. It checks the original DT,
    // screen/USB/XNU/volume ranges, and VM inventory before publication.
    unsigned zero=0;
    if (!__atomic_compare_exchange_n(&receipt,&zero,1u,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return;
    if (!l || !valid(*l)) return;
    reservation=*l;
    __atomic_store_n(&receipt,2u,__ATOMIC_RELEASE);
}
extern "C" bool plr_adsp_dma_matches(const PlrAudioLease *l) {
    // Before either IRQ is attached, compare the proposed permit with
    // the immutable reservation handed to this kernel, not just its CRC.
    return l && __atomic_load_n(&receipt,__ATOMIC_ACQUIRE)==2 &&
           !__builtin_memcmp(&reservation,l,sizeof(reservation));
}
extern "C" bool plr_adsp_dma_bind(const Permit *input) {
    if (!input || !plr_adsp_dma_matches(&input->reservation) || pages || regs ||
        pair.status().stage!=Stage::Empty || __atomic_load_n(&owner,__ATOMIC_ACQUIRE)) return false;
    const Permit p=*input;
    if (!permitted(reservation,p) || p.scm->ops->smc!=Sm8750ScmSmcInstruction) return false;
    const auto pa=plrAudioRpcBase(&reservation);
    if (pa+mappedBytes>reservation.pool+reservation.poolBytes) return false;
    for (unsigned i=0;i<mappedBytes;i+=page)
        if (pmap_valid_page(static_cast<ppnum_t>((pa+i)>>PAGE_SHIFT))) return false;
    uint64_t vm=0;
    if (!p.owners(p.cookie,p,vm) || vm!=hostVms ||
        !p.scmPages(p.cookie,p,pa+argsOffset,pa+argsOffset+page)) return false;
    pages=openMap(pa,mappedBytes,kIOMapCopybackCache);
    if (!pages) return false;
    regs=openMap(0x15000000,mapBytes,kIOMapInhibitCache);
    if (!regs) { closeMaps(); return false; }
    mmio={reinterpret_cast<volatile unsigned char *>(regs->getVirtualAddress()),mapBytes};
    Resources r{{},reinterpret_cast<uint8_t *>(pages->getVirtualAddress()),physical,clean,invalidate};
    if (ArmSmmu4KBindMmio(&mmio,&r.io) || !pair.install(reservation,p,r)) {
        const auto stage=pair.status().stage;
        if (stage==Stage::Empty || stage==Stage::Retired) closeMaps();
        return false;
    }
    return true;
}
extern "C" bool plr_adsp_dma_pcm(uint64_t generation,Pcm *out) {
    return out && pair.pcm(generation,*out);
}
extern "C" bool plr_adsp_dma_clean(uint64_t generation,const void *p,unsigned n) {
    return pair.flush(generation,p,n);
}
extern "C" bool plr_adsp_dma_withdraw(uint64_t generation) {
    return pair.withdraw(generation);
}
extern "C" bool plr_adsp_dma_retire(uint64_t generation) {
    if (!pair.retire(generation)) return false;
    closeMaps();
    return true;
}
extern "C" void plr_adsp_dma_status(Status *out) {
    if (out) *out=pair.status();
}
}
