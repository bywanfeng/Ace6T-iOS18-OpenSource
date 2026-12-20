// SPDX-License-Identifier: BSD-2-Clause-Patent
// PLR110 C.11 audio domains. Only the serialized ADSP worker may operate
// this backend. Leases, callback targets and memory stay pinned across
// errors. An observer, EFI allocation or PAS response cannot mint a lease.
#pragma once
#include "PlrAdspGrant.hpp"
#include "ArmSmmu4KStreams.h"
#include "ArmSmmu4KTableMemory.h"
#include "Sm8750Scm.h"

namespace plraudio::domain {
constexpr uint32_t pcmIova=0x18000000;  // C.11 audio_cnss_resv_region ends here.
constexpr uint32_t mappedBytes=208*page; // whole 16K XNU pages, incl. both table pools
constexpr uint32_t argsOffset=PlrAudioRpcBytes;
constexpr uint64_t hostVms=1ULL<<3, audioVms=(1ULL<<22)|(1ULL<<37);
static_assert(argsOffset+2*page==PlrAudioPcmOffset && mappedBytes+3*page==PlrAudioPoolBytes);
enum class Stage : unsigned { Empty, Checked, Tables, Assigned, Contexts, Routed, Published, Withdrawn, Retired, Isolated };
enum class Error : unsigned { None, Invalid, NoAuthority, Map, Inventory, InUse, Tables, Scm, Owners, Context, Stream, Readback, Stale, Drain, Teardown };
struct Status {
    uint64_t generation;
    Stage stage;
    Error error;
    unsigned programmed,attached;
    bool donated,uncertain;
};
struct Assignment {
    unsigned bank,asid,slot[4];
    uint32_t iova;
};
struct Permit {
    PlrAudioLease reservation;
    uint64_t generation;
    Assignment route[2];
    void *cookie;
    // Platform owner, not the polling worker. Check persistent global
    // config exclusion, ASID/slot/bank leases, power, ACTLR, fault IRQs,
    // cacheability/alias exclusion, ADSP generation, and ownership of
    // these exact EFI pages. Require every master drained when requested.
    bool (*held)(void *,const Permit &,bool drained);
    // Independent current owner bitmap for the ENTIRE PD heap.
    bool (*owners)(void *,const Permit &,uint64_t &);
    // Only for a platform authorized to use MP_ASSIGN on this memory.
    // A TZ-visible command page and the extended arguments page must
    // each be approved. Never place SCM arguments in a DSP data page.
    bool (*scmPages)(void *,const Permit &,uint64_t,uint64_t);
    Sm8750Scm *scm;
};
struct Pcm {
    uint64_t generation,epoch,key,physical,device;
    uint8_t *cpu;
    unsigned bytes;
};
struct Resources {
    ArmSmmu4KIo io;
    uint8_t *cpu;
    uint64_t (*physical)(const void *);
    void (*clean)(const void *,size_t);
    void (*invalidate)(const void *,size_t);
};
inline bool permitted(const PlrAudioLease &boot,const Permit &p) {
    if (!valid(boot) || __builtin_memcmp(&p.reservation,&boot,sizeof(boot)) ||
        !p.generation || !p.cookie || !p.held || !p.owners || !p.scmPages || !p.scm ||
        !p.scm->ops || !p.scm->ops->smc || !p.scm->ops->now_us || !p.scm->ops->sleep_us ||
        p.route[0].bank==p.route[1].bank || p.route[0].asid==p.route[1].asid ||
        p.route[1].iova!=pcmIova) return false;
    const uint32_t va=p.route[0].iova;
    // Three native table pages cannot straddle a 2 MiB leaf-table boundary.
    if (!va || (va&(page-1)) || (va&0x1fffff)+rpcBytes>0x200000) return false;
    for (unsigned i=0;i<8;++i) {
        const auto &a=p.route[i/4];
        if (!a.asid || a.asid>255 || a.bank>=128 || a.slot[i%4]>=128) return false;
        for (unsigned j=0;j<i;++j)
            if (a.slot[i%4]==p.route[j/4].slot[j%4]) return false;
    }
    return p.held(p.cookie,p,true);
}

class Pair {
    static constexpr unsigned budget=4096;
    struct Lane {
        ArmSmmu4KConfig config;
        ArmSmmu4KRange range;
        ArmSmmu4KResult built;
        ArmSmmu4KContextConfig ctx;
        ArmSmmu4KTableMemory tables;
        ArmSmmu4KTableIo tableIo;
        ArmSmmu4KStream ids[4];
        ArmSmmu4KStreamState state;
        bool audit(const ArmSmmu4KIo *io,unsigned bank) const {
            unsigned char visited[3];
            ArmSmmu4KAuditRegion region{&range,1,3,1536,visited,sizeof(visited)};
            ArmSmmu4KAuditConfig ac{tableIo,&region,nullptr};
            ArmSmmu4KAuditResult result{};
            const auto rc=io ? ArmSmmu4KObserveAuditedContext(io,bank,&ctx,&ac,&result) :
                                ArmSmmu4KAuditDeclaredContext(&ctx,&ac,&result);
            return !rc && result.complete && result.lower.complete &&
                result.lower.descriptor_reads==1536 && result.lower.leaf_pages==range.bytes/page;
        }
        bool leaf(uint64_t io,uint64_t pa) const {
            if (io<range.iova || (io&(page-1)) || io-range.iova>=range.bytes ||
                pa!=range.physical+(io-range.iova)) return false;
            uint64_t base=built.root_physical;
            for (unsigned shift=30;shift>=12;shift-=9) {
                uint64_t entry=0;
                if (tableIo.read_descriptor(tableIo.cookie,base+((io>>shift)&511)*8,&entry) ||
                    (entry&3)!=3) return false;
                // Unique one-range, three-page graph. Recheck permissions
                // as well as the PA. WB/WA, inner-shareable, RW, nG, AF,
                // UXN and PXN. A matching PA with execution enabled fails.
                constexpr uint64_t leafAttrs=(3ULL<<53)|(1u<<11)|(1u<<10)|
                    (3u<<8)|(1u<<6)|(1u<<2)|3u;
                const auto expected=shift==12 ? pa|leafAttrs : (base+page)|3ULL;
                if (entry!=expected) return false;
                base=entry&0x0000fffffffff000ULL;
            }
            return base==pa;
        }
    } lane[2];
    Resources r;
    Permit permit;
    Binding binding;
    Status s{};
    unsigned polls{};
    uint32_t geometry{};
    bool held(bool drained) const {
        return permit.held(permit.cookie,permit,drained);
    }
    bool owns(uint64_t wanted) const {
        uint64_t bits=0;
        return permit.owners(permit.cookie,permit,bits) && bits==wanted;
    }
    bool cpuPages() const {
        const auto start=plrAudioRpcBase(&permit.reservation);
        if (!r.cpu || (uintptr_t(r.cpu)&16383) || uintptr_t(r.cpu)>UINTPTR_MAX-mappedBytes ||
            !r.physical || !r.clean || !r.invalidate || !r.io.read32 || !r.io.read64 ||
            !r.io.write32 || !r.io.write64 || !r.io.barrier || r.io.register_bytes!=mapBytes) return false;
        for (unsigned off=0;off<mappedBytes;off+=page)
            if (r.physical(r.cpu+off)!=start+off) return false;
        return start+mappedBytes<=permit.reservation.pool+permit.reservation.poolBytes;
    }
    // OnePlus fastrpc_init_create_static_process and qcom_scm_assign_mem.
    // Payload and extension occupy separate, AP-only, 4K pages.
    bool transfer(bool give) {
        const auto &l=permit.reservation;
        const uint64_t pa=plrAudioRpcBase(&l)+argsOffset;
        if (!held(true) || !owns(give?hostVms:audioVms) || !cpuPages() ||
            !permit.scmPages(permit.cookie,permit,pa,pa+page)) return false;
        int available=0;
        Sm8750SmcResult result{};
        if (Sm8750ScmIsAvailable(permit.scm,Sm8750ScmSvcMp,0x16,&available,&result) ||
            !available || result.x1!=1 || !held(true) || !owns(give?hostVms:audioVms) ||
            !permit.scmPages(permit.cookie,permit,pa,pa+page)) return false;
        struct Vm { uint32_t id,perm; uint64_t ctx; uint32_t size,pad; };
        static_assert(sizeof(Vm)==24);
        auto *buf=r.cpu+argsOffset;
        __builtin_memset(buf,0,2*page);
        const uint32_t source[]={give?3u:22u,37u};
        const uint64_t region[]={l.heap,l.heapBytes};
        const Vm targets[]={{give?22u:3u,7,0,0,0},{37,7,0,0,0}};
        const uint64_t extra[]={give?4u:8u,pa+128,give?48u:24u,0};
        __builtin_memcpy(buf,source,give?4:8);
        __builtin_memcpy(buf+64,region,sizeof(region));
        __builtin_memcpy(buf+128,targets,give?48:24);
        __builtin_memcpy(buf+page,extra,sizeof(extra));
        r.clean(buf,2*page);
        if (!held(true)) return false;
        s.uncertain=true; // A failed/late secure call must not be retried blindly.
        if (Sm8750ScmAssignMemory(permit.scm,pa+64,pa,pa+page,&result) ||
            !result.calls || result.x0 || result.x1 || !held(true) ||
            !owns(give?audioVms:hostVms)) return false;
        s.uncertain=false;
        s.donated=give;
        return true;
    }
    bool prepare() {
        struct Reader {
            const ArmSmmu4KIo &io;
            bool failed;
            uint32_t read(unsigned at) {
                uint32_t value=0;
                if (io.read32(io.cookie,at,&value)) failed=true;
                return value;
            }
        } w{r.io,false};
        Inventory inv{};
        if (inspect(w,inv)!=Vacant || w.failed) return false;
        const auto id0=w.read(0x20),id1=w.read(0x24),id2=w.read(0x28);
        if (w.failed || (id1>>31) || (id1&255)!=inv.banks || (id0&255)!=inv.slots) return false;
        geometry=id1;
        for (unsigned d=0;d<2;++d) {
            auto &v=lane[d];
            const auto &q=permit.route[d];
            if (q.bank>=inv.banks-1 || q.bank<((id1>>16)&255)) return false;
            const auto cb=((2u<<((id1>>28)&7))+q.bank)*page;
            if (cb>mapBytes-page || w.read(cb)&1 || w.read(cb+0x58) || w.failed) return false;
            for (unsigned k=0;k<4;++k) v.ids[k]={q.slot[k],sid[d][k]};
            ArmSmmu4KStreamResult check{};
            if (ArmSmmu4KCheckFaultedStreams(&r.io,v.ids,4,q.bank,&check) ||
                check.streams_verified!=4 || check.id0!=id0) return false;
            const auto off=d?unsigned(PlrAudioPcmOffset):0u;
            const auto n=d?pcmBytes:rpcBytes;
            const uint64_t pa=plrAudioRpcBase(&permit.reservation)+off;
            v.config={32,36,pa+n,n/page};
            v.range={q.iova,pa,n,ArmSmmu4KRead|ArmSmmu4KWrite,1,3};
            v.ctx={&v.config,nullptr,&v.built,nullptr,id0,id2,q.asid,1,0,d?0u:1u,0};
            auto *table=reinterpret_cast<uint64_t *>(r.cpu+off+n);
            if (!held(true) || ArmSmmu4KBuild(&v.config,&v.range,1,table,3,&v.built) ||
                v.built.table_pages!=3 || v.built.leaf_pages!=n/page) return false;
            v.tables={1,{{table,pa+n,3},{}}};
            __builtin_memset(r.cpu+off,0,n);
            r.clean(r.cpu+off,n+3*page);
            if (ArmSmmu4KBindTableMemory(&v.tables,&v.tableIo) || !v.audit(nullptr,q.bank)) return false;
        }
        return held(true) && cpuPages() && owns(hostVms);
    }
    bool observe(bool full) {
        if (!held(false) || !owns(audioVms) || !s.donated || s.uncertain) return false;
        for (unsigned d=0;d<2;++d) {
            auto &v=lane[d];
            ArmSmmu4KStreamResult out{};
            const auto rc=full ? ArmSmmu4KObserveStreams(&r.io,&v.state,&v.ctx,&out) :
                                 ArmSmmu4KObserveOwnedStreams(&r.io,&v.state,&v.ctx,&out);
            if (rc || out.streams_verified!=4 || out.context.id1!=geometry ||
                out.context.id2!=v.ctx.id2) return false;
        }
        return held(false);
    }
    bool preprogram(unsigned d) {
        const auto &v=lane[d];
        const auto bank=permit.route[d].bank;
        uint32_t id0=0,id1=0,id2=0,fsr=0;
        if (r.io.read32(r.io.cookie,0x20,&id0) || id0!=v.ctx.id0 ||
            r.io.read32(r.io.cookie,0x24,&id1) || id1!=geometry ||
            r.io.read32(r.io.cookie,0x28,&id2) || id2!=v.ctx.id2) return false;
        const auto cb=((2u<<((id1>>28)&7))+bank)*page;
        return cb<=mapBytes-page && !r.io.read32(r.io.cookie,cb+0x58,&fsr) && !fsr &&
               v.audit(nullptr,bank) && held(true) && owns(audioVms);
    }
    bool revoke(Error why) {
        if (s.stage==Stage::Published) {
            auto *expected=static_cast<const Binding*>(&binding);
            if (!__atomic_compare_exchange_n(&owner,&expected,static_cast<const Binding *>(nullptr),
                                             false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
                s.uncertain=true;
        }
        s.stage=Stage::Withdrawn;
        s.error=why;
        return false;
    }
    bool fail(Error e) {
        revoke(e);
        retire(s.generation);
        return false;
    }
    bool live(uint64_t g) {
        if (!g || g!=s.generation || s.stage!=Stage::Published) return false;
        if (__atomic_load_n(&owner,__ATOMIC_ACQUIRE)!=&binding || !observe((++polls&15)==0))
            return revoke(Error::Readback);
        return true;
    }
    static bool current(const RpcGrant &g) {
        const auto *b=__atomic_load_n(&owner,__ATOMIC_ACQUIRE);
        if (!b || b->grant.current!=current || !b->cookie || !g.generation || b->generation!=g.generation) return false;
        auto &v=b->grant;
        return g.epoch==v.epoch && g.key==v.key && g.heap==v.heap && g.iova==v.iova &&
               g.physical==v.physical && g.base==v.base && g.bytes==v.bytes &&
               g.clean==v.clean && g.invalidate==v.invalidate && static_cast<Pair *>(b->cookie)->live(g.generation);
    }
    static bool heap(void *cookie,uint64_t g,uint64_t at,unsigned n,uint32_t a,uint32_t b) {
        auto &self=*static_cast<Pair *>(cookie);
        if (g!=self.s.generation || self.s.stage!=Stage::Published || at!=self.permit.reservation.heap ||
            n!=PlrAudioPdBytes || a!=22 || b!=37) return false;
        return (self.held(false) && self.owns(audioVms)) || self.revoke(Error::Owners);
    }
    static bool routes(void *cookie,uint64_t g,const uint16_t *ids,unsigned n) {
        auto &self=*static_cast<Pair *>(cookie);
        if (g!=self.s.generation || self.s.stage!=Stage::Published || !ids || n!=4 ||
            __builtin_memcmp(ids,sid[0],8)) return false;
        return self.observe(true) || self.revoke(Error::Readback);
    }
    static bool translate(void *cookie,uint64_t g,const uint8_t *cpu,uint64_t io,uint64_t pa) {
        auto &self=*static_cast<Pair *>(cookie);
        const auto &v=self.lane[0];
        if (g!=self.s.generation || self.s.stage!=Stage::Published) return false;
        return (v.leaf(io,pa) && cpu==self.r.cpu+(io-v.range.iova) &&
                self.r.physical(cpu)==pa) || self.revoke(Error::Map);
    }
public:
    Pair()=default;
    Pair(const Pair &)=delete;
    Pair &operator=(const Pair &)=delete;
    Status status() const { return s; }
    bool install(const PlrAudioLease &boot,const Permit &p,const Resources &res) {
        // Single-use storage protects pinned descriptor addresses and stale callbacks.
        if (s.stage!=Stage::Empty || !permitted(boot,p) || __atomic_load_n(&owner,__ATOMIC_ACQUIRE)) return false;
        s.generation=p.generation; permit=p; r=res;
        if (!cpuPages() || !owns(hostVms)) return fail(Error::Map);
        s.stage=Stage::Checked;
        if (!prepare()) return fail(Error::Inventory);
        s.stage=Stage::Tables;
        if (!transfer(true)) return fail(Error::Scm);
        s.stage=Stage::Assigned;
        for (unsigned d=0;d<2;++d) {
            auto &v=lane[d];
            const auto bank=permit.route[d].bank;
            ArmSmmu4KStreamResult check{};
            if (!held(true) || !owns(audioVms) ||
                ArmSmmu4KCheckFaultedStreams(&r.io,v.ids,4,bank,&check) ||
                !preprogram(d)) return fail(Error::InUse);
            ArmSmmu4KProgramResult result{};
            if (ArmSmmu4KProgramDisabledContext(&r.io,bank,&v.ctx,budget,&result)) {
                if (result.writes && result.must_retain_tables) s.uncertain=true;
                return fail(Error::Context);
            }
            s.programmed|=1u<<d;
            if (!held(true) || !v.audit(&r.io,bank)) return fail(Error::Readback);
        }
        s.stage=Stage::Contexts;
        for (unsigned d=0;d<2;++d) {
            auto &v=lane[d];
            ArmSmmu4KStreamResult out{};
            if (!held(true) || !owns(audioVms) ||
                ArmSmmu4KAttachStreams(&r.io,&v.state,v.ids,4,permit.route[d].bank,&v.ctx,&out)) {
                if (v.state.poisoned) s.uncertain=true;
                return fail(Error::Stream);
            }
            s.attached|=1u<<d;
        }
        s.stage=Stage::Routed;
        if (!held(true) || !observe(true) || !cpuPages()) return fail(Error::Readback);
        for (unsigned d=0;d<2;++d)
            if (!lane[d].audit(&r.io,permit.route[d].bank)) return fail(Error::Readback);
        if (!held(true) || !owns(audioVms)) return fail(Error::Owners);
        auto &l=permit.reservation;
        binding={{l.epoch,l.key,l.heap,plrAudioRpcBase(&l),rpcTag|permit.route[0].iova,
                  r.cpu,rpcBytes,current,r.clean,r.invalidate,s.generation},
                 s.generation,this,heap,translate,routes,&l};
        const Binding *nil=nullptr;
        if (!__atomic_compare_exchange_n(&owner,&nil,static_cast<const Binding *>(&binding),
                                         false,__ATOMIC_RELEASE,__ATOMIC_RELAXED)) return fail(Error::InUse);
        s.stage=Stage::Published;
        return true;
    }
    bool pcm(uint64_t g,Pcm &out) {
        out={};
        if (!live(g)) return false;
        auto *base=r.cpu+PlrAudioPcmOffset;
        const auto pa=plrAudioRpcBase(&permit.reservation)+PlrAudioPcmOffset;
        for (unsigned off=0;off<pcmBytes;off+=page)
            if (r.physical(base+off)!=pa+off || !lane[1].leaf(pcmIova+off,pa+off)) return revoke(Error::Map);
        out={g,permit.reservation.epoch,permit.reservation.key,pa,pcmTag|pcmIova,base,pcmBytes};
        return true;
    }
    bool flush(uint64_t g,const void *data,unsigned n) {
        Pcm out{};
        if (!n || n>pcmBytes || !pcm(g,out) || uintptr_t(data)-uintptr_t(out.cpu)>pcmBytes-n) return false;
        r.clean(data,n);
        return live(g);
    }
    bool withdraw(uint64_t g) {
        if (!g || g!=s.generation || s.stage!=Stage::Published) return false;
        revoke(Error::None);
        return true;
    }
    bool retire(uint64_t g) {
        if (!g || g!=s.generation) return false;
        if (s.stage==Stage::Published) withdraw(g);
        if (s.stage!=Stage::Withdrawn) return false;
        if (!s.attached && !s.programmed && !s.donated && !s.uncertain) {
            s.stage=Stage::Retired;
            return true;
        }
        // No MMIO write without an exclusive lease AND proven quiescence.
        // If teardown is ambiguous the mappings remain pinned until reset.
        if (!held(true)) {
            if (s.error==Error::None) s.error=Error::Drain;
            return false;
        }
        for (unsigned n=2;n;--n) {
            const unsigned d=n-1,bit=1u<<d;
            auto &v=lane[d];
            if (s.attached&bit) {
                ArmSmmu4KStreamResult result{};
                if (!held(true) || ArmSmmu4KFaultStreams(&r.io,&v.state,&result) ||
                    result.streams_faulted!=4) { s.uncertain=true; continue; }
                s.attached&=~bit;
            }
            if (s.programmed&bit) {
                ArmSmmu4KProgramResult result{};
                if (!held(true) || v.state.poisoned ||
                    ArmSmmu4KDisableOwnedContext(&r.io,permit.route[d].bank,&v.ctx,budget,&result) ||
                    !result.disabled_verified || !result.tlb_synchronized || result.must_retain_tables)
                    s.uncertain=true;
                else s.programmed&=~bit;
            }
        }
        if (s.uncertain || s.attached || s.programmed || (s.donated && !transfer(false))) {
            s.stage=Stage::Isolated;
            if (s.error==Error::None || s.error==Error::Drain) s.error=Error::Teardown;
            return false;
        }
        s.stage=Stage::Retired;
        return true;
    }
};
#ifdef KERNEL
extern "C" bool plr_adsp_dma_bind(const Permit *);
extern "C" bool plr_adsp_dma_pcm(uint64_t,Pcm *);
extern "C" bool plr_adsp_dma_clean(uint64_t,const void *,unsigned);
extern "C" bool plr_adsp_dma_withdraw(uint64_t);
extern "C" bool plr_adsp_dma_retire(uint64_t);
extern "C" void plr_adsp_dma_status(Status *);
#endif
}
