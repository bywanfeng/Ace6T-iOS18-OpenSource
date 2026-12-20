// SPDX-License-Identifier: BSD-2-Clause-Patent
// PLR110 C.11. A CPU allocation, a vacant stream and a remote VMID grant
// are independent facts. This consumer never assigns memory or writes MMIO.
#pragma once
#include "PlrAudioLease.h"

namespace plraudio {
struct RpcGrant {
    uint64_t epoch,key,heap,physical,iova;
    uint8_t *base;
    unsigned bytes;
    bool (*current)(const RpcGrant &);
    void (*clean)(const void *,size_t);
    void (*invalidate)(const void *,size_t);
    uint64_t generation{}; // Distinguish reacquisition of the same EFI pages.
};
namespace domain {
constexpr uint32_t page=4096;
constexpr unsigned rpcBytes=PlrAudioRpcBytes - 3*page;
constexpr unsigned pcmBytes=PlrAudioPcmBytes - 3*page;
constexpr uint64_t rpcTag=4ULL<<56, pcmTag=1ULL<<32;
static_assert(rpcBytes==195*page && pcmBytes==3*page, "DSP data/table split");
// Each C11 mask ignores ONE bit. Expand both routes to four exact IDs
// per domain for ArmSmmu4K, which deliberately disallows masked installs.
constexpr uint16_t sid[2][4]={{0x1004,0x1084,0x1044,0x1064},
                               {0x1001,0x1081,0x1041,0x1061}};
struct Inventory {
    uint32_t slots,banks,freeSlots,freeBanks,rpcHits,pcmHits;
    uint32_t exact[8],bank[2];
};
enum Survey : unsigned { Unavailable, Geometry, FaultPolicy, Occupied, Capacity, Unstable, Vacant };
constexpr uint32_t mapBytes=0x100000;
inline bool valid(const PlrAudioLease &l) {
    const uint64_t pair[2]={l.heap,l.heapBytes};
    return plrAudioBound(&l,l.epoch,l.key,pair,sizeof(pair));
}
// All reads are from the same apps SMMU window as the board's audio survey.
// No probe by writing masks. Read a complete second pass and reject changes.
// A survey is an observation only, never authority to attach a bank.
template<class Window>
Survey inspect(Window &w, Inventory &out) {
    out={};
    struct Snapshot {
        uint32_t id0,id1,control,fault,smr[128],route[128],controlBank[128];
    } s{};
    for (unsigned pass=0;pass<2;++pass) {
        auto check=[&](uint32_t offset,uint32_t &value) {
            const uint32_t v=w.read(offset);
            if (pass) return value==v;
            value=v;
            return true;
        };
        if (!check(0x20,s.id0) || !check(0x24,s.id1) || !check(0,s.control)) return Unstable;
        const bool exids=(s.id0&256u)!=0;
        const unsigned slots=s.id0&255u, banks=s.id1&255u, s2=(s.id1>>16)&255u;
        const unsigned pages=2u<<((s.id1>>28)&7u);
        if (!(s.id0&(1u<<27)) || !slots || slots>128 || banks>128 || banks<=s2 ||
            (s.id1>>31) || banks>pages || pages+banks>mapBytes/page ||
            (!exids && ((s.id0>>9)&15u)<13)) return Geometry;
        if (!check(0x48,s.fault)) return Unstable;
        if ((s.control&0x407u)!=0x406u || bool(s.control&8)!=exids || s.fault) return FaultPolicy;
        Inventory a{};
        a.slots=slots; a.banks=banks;
        bool used[128]{};
        const uint32_t mask=exids?0xffffu:((1u<<((s.id0>>9)&15u))-1u);
        for (unsigned i=0;i<slots;++i) {
            if (!check(0x800+4*i,s.smr[i]) || !check(0xc00+4*i,s.route[i])) return Unstable;
            const uint32_t m=s.smr[i], r=s.route[i];
            if (!(exids?(r&(1u<<10)):(m&(1u<<31)))) {
                if (r==(2u<<16)) {
                    if (a.freeSlots<8) a.exact[a.freeSlots]=i;
                    ++a.freeSlots;
                }
                continue;
            }
            if (!(r&(3u<<16))) {
                if ((r&255u)>=banks) return Geometry;
                used[r&255u]=true;
            }
            for (unsigned d=0;d<2;++d) for (unsigned k=0;k<4;++k) {
                if (!((m^sid[d][k]) & mask & ~(m>>16)))
                    (d?a.pcmHits:a.rpcHits) |= 1u<<k;
            }
        }
        // Keep the last bank and every routed/active bank out of the proposal.
        for (unsigned i=banks-1;i>s2;) {
            --i;
            if (used[i]) continue;
            if (!check((pages+i)*page,s.controlBank[i])) return Unstable;
            if (s.controlBank[i]&1u) continue;
            if (a.freeBanks<2) a.bank[a.freeBanks]=i;
            ++a.freeBanks;
        }
        if (pass) out=a;
    }
    if (out.rpcHits || out.pcmHits) return Occupied;
    if (out.freeSlots<8 || out.freeBanks<2) return Capacity;
    return Vacant;
}

// An attached owner must pin every object and hold the configuration lease
// across this call and the entire transaction. It supplies actual translations
// and VM ownership readback, not boot arguments or a userspace address.
struct Binding {
    RpcGrant grant;
    uint64_t generation;
    void *cookie;
    bool (*ownsHeap)(void *,uint64_t,uint64_t,unsigned,uint32_t,uint32_t);
    bool (*translate)(void *,uint64_t,const uint8_t *,uint64_t,uint64_t);
    bool (*routes)(void *,uint64_t,const uint16_t *,unsigned);
    const PlrAudioLease *reservation{};
};
inline bool authorize(const PlrAudioLease &l,const Binding &b,RpcGrant &out) {
    out={};
    if (!valid(l) || !b.generation || !b.ownsHeap || !b.translate || !b.routes) return false;
    const RpcGrant &g=b.grant;
#ifdef KERNEL
    if (!g.generation || !b.reservation || !b.cookie) return false;
#endif
    if ((g.generation || b.reservation) && (g.generation!=b.generation || !b.reservation ||
        __builtin_memcmp(&l,b.reservation,sizeof(l)))) return false;
    const uint64_t io=g.iova & UINT32_MAX;
    if (g.epoch!=l.epoch || g.key!=l.key || g.heap!=l.heap ||
        g.physical!=plrAudioRpcBase(&l) || (g.iova&~uint64_t(UINT32_MAX))!=rpcTag ||
        !io || (io&(page-1)) || io+rpcBytes>(1ULL<<32) || g.bytes!=rpcBytes ||
        !g.base || (uintptr_t(g.base)&(page-1)) || uintptr_t(g.base)>UINTPTR_MAX-rpcBytes ||
        !g.current || !g.clean || !g.invalidate || !g.current(g)) return false;
    if (!b.ownsHeap(b.cookie,b.generation,l.heap,l.heapBytes,22,37) ||
        !b.routes(b.cookie,b.generation,sid[0],4)) return false;
    for (unsigned off=0;off<rpcBytes;off+=page)
        if (!b.translate(b.cookie,b.generation,g.base+off,io+off,g.physical+off)) return false;
    if (!g.current(g)) return false;
    out=g;
    return true;
}
// Private receipt, used only by the serialized ADSP worker.
#ifdef KERNEL
extern const Binding *owner;
extern "C" void plr_adsp_dma_boot(const PlrAudioLease *);
extern "C" bool plr_adsp_dma_matches(const PlrAudioLease *);
extern "C" bool plr_adsp_dma_withdraw(uint64_t);
#else
static const Binding *owner;
#endif
}
static inline void surveyRpc(const PlrAudioLease &lease) {
    if (!domain::valid(lease) || __atomic_load_n(&domain::owner,__ATOMIC_ACQUIRE)) return;
#if defined(KERNEL) && defined(__arm64__)
    static unsigned sampled;
    if (!__atomic_exchange_n(&sampled,1u,__ATOMIC_ACQ_REL)) {
        Ace6tIoWindow window;
        domain::Inventory m{};
        const auto state=window.open(0x15000000,domain::mapBytes) ?
            domain::inspect(window,m) : domain::Unavailable;
        IOLog("PLR adomain v1 state=%u slots=%u banks=%u free=%u idle=%u rpc=%u pcm=%u owner=0\n",
              unsigned(state),m.slots,m.banks,m.freeSlots,m.freeBanks,m.rpcHits,m.pcmHits);
    }
#endif
}
static inline bool acquireRpc(const PlrAudioLease &lease,RpcGrant &out) {
    out={};
    if (!domain::valid(lease)) return false;
    const domain::Binding *binding=__atomic_load_n(&domain::owner,__ATOMIC_ACQUIRE);
    if (binding) return domain::authorize(lease,*binding,out);
    surveyRpc(lease);
    return false;
}
} // namespace plraudio
