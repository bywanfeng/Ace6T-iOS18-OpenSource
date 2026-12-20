// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host fixtures only. No platform MMIO, DMA, attach, allocation or SCM calls.
#if defined(KERNEL) || defined(NDEBUG)
#error Host assertions are required
#endif
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#ifdef PLR_DOMAIN_WINDOW
// A separate binary selects only the kernel survey branch in a temporary copy.
// Stand-ins for its two platform interfaces never touch memory outside Window.
struct Ace6tIoWindow {
    bool open(uint32_t,uint32_t);
    uint32_t read(uint32_t);
};
static void IOLog(const char *,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned);
#endif
#include "PlrAdspGrant.hpp"
#ifdef PLR_DOMAIN_LOCAL
#include "ArmSmmu4KStreams.h"
#include "ArmSmmu4KTableMemory.h"
#endif

namespace {
using namespace plraudio;
using namespace plraudio::domain;
static_assert(sizeof(uintptr_t)==8 && sizeof(PlrAudioLease)==64);
static_assert(rpcTag==(4ULL<<56) && pcmTag==(1ULL<<32));
constexpr uint16_t expected[2][4]={{0x1004,0x1084,0x1044,0x1064},{0x1001,0x1081,0x1041,0x1061}};
constexpr unsigned fault=2u<<16;
constexpr unsigned cb(unsigned i) { return (16+i)*page; }

struct Window {
    uint32_t words[mapBytes/4];
    unsigned pass,drift;
    uint32_t &reg(unsigned at) {
        assert(!(at&3u) && at<mapBytes);
        return words[at/4];
    }
    void reset(bool ex) {
        std::memset(words,0,sizeof(words));
        pass=0; drift=UINT32_MAX;
        reg(0)=0x406|(ex?8:0);
        reg(0x20)=(1u<<30)|(1u<<27)|(13u<<9)|(ex?256u:0)|16u;
        reg(0x24)=(3u<<28)|(2u<<16)|12;
        reg(0x28)=0x1222;
        for (unsigned i=0;i<16;++i) reg(0xc00+4*i)=fault;
    }
    uint32_t read(unsigned at) {
        if (at==0x20) ++pass;
        return reg(at)^(at==drift && pass==2);
    }
    void route(unsigned slot,uint16_t stream,unsigned bank,unsigned mask=0) {
        const bool ex=reg(0x20)&256;
        reg(0x800+4*slot)=stream|(mask<<16)|(ex?0:1u<<31);
        reg(0xc00+4*slot)=bank|(ex?1024u:0);
    }
} w;

void surveys(bool ex) {
    Inventory a{};
    auto test=[&](Survey status) {
        w.pass=0;
        assert(inspect(w,a)==status);
        if (status==Geometry || status==FaultPolicy || status==Unstable)
            assert(!a.slots && !a.banks && !a.freeSlots && !a.freeBanks);
    };
    w.reset(ex);
    test(Vacant);
    assert(a.slots==16 && a.freeSlots==16 && a.banks==12 && a.freeBanks==9);
    assert(a.bank[0]==10 && a.bank[1]==9 && !a.rpcHits && !a.pcmHits);
    for (unsigned i=0;i<8;++i) assert(a.exact[i]==i);
    // Drift across any register of a complete pair of surveys must discard the proposal.
    for (auto at:{0x20u,0x24u,0u,0x48u}) { w.drift=at; test(Unstable); }
    for (unsigned i=0;i<16;++i) for (auto base:{0x800u,0xc00u}) {
        w.drift=base+4*i; test(Unstable);
    }
    for (unsigned i=2;i<=10;++i) { w.drift=cb(i); test(Unstable); }
    for (unsigned bit:{1u,2u,4u,8u,1024u}) { w.reset(ex); w.reg(0)^=bit; test(FaultPolicy); }
    w.reset(ex); w.reg(0x48)=1; test(FaultPolicy);
    for (unsigned count:{0u,129u,255u}) {
        w.reset(ex); w.reg(0x20)=(w.reg(0x20)&~255u)|count; test(Geometry);
    }
    w.reset(ex); w.reg(0x20)^=1u<<27; test(Geometry);
    w.reset(ex); w.reg(0x20)^=1u<<9; test(ex?Vacant:Geometry);
    for (unsigned id1:{0xb002000cu,0x30020002u,0x30020011u,0x70000081u}) {
        w.reset(ex); w.reg(0x24)=id1; test(Geometry);
    }
    w.reset(ex); w.route(4,0x1f00,12); test(Geometry);
    // Maximum accepted arrays. Bank 127 is withheld and the 127th slot can conflict.
    w.reset(ex); w.reg(0x20)+=128-16; w.reg(0x24)=0x60000080;
    for (unsigned i=16;i<128;++i) w.reg(0xc00+4*i)=fault;
    test(Vacant); assert(a.freeSlots==128 && a.freeBanks==127 && a.bank[0]==126);
    w.route(127,0x1061,3); test(Occupied); assert(a.pcmHits==8);
    for (unsigned d=0;d<2;++d) for (unsigned i=0;i<4;++i) {
        assert(expected[d][i]==sid[d][i]);
        for (unsigned policy:{3u,1u<<16,fault}) {
            w.reset(ex); w.route(3,expected[d][i],policy); test(Occupied);
            assert((d?a.pcmHits:a.rpcHits)==(1u<<i) && !(d?a.rpcHits:a.pcmHits));
        }
        w.reset(ex);
        w.route(4,expected[d][i],3,i<2?0x80:0x20); test(Occupied);
        assert((d?a.pcmHits:a.rpcHits)==(i<2?3u:12u));
    }
    w.reset(ex); w.route(1,0x1000,4,0xff); test(Occupied);
    assert(a.rpcHits==15 && a.pcmHits==15);
    if (ex) {
        w.reset(ex); w.route(2,0x9004,3); test(Vacant);
        w.route(2,0x9004,3,0x8000); test(Occupied); assert(a.rpcHits==1);
    }
    w.reset(ex);
    // A stale SMR value with no VALID flag is not an owner. Non-fault slots cannot be leased.
    w.reg(0x800)=0x1004;
    for (unsigned i=0;i<8;++i) w.reg(0xc00+4*i)=0;
    test(Vacant); assert(a.freeSlots==8 && a.exact[0]==8);
    w.reg(0xc20)=0; test(Capacity); assert(a.freeSlots==7);
    w.reset(ex);
    w.route(8,0x1500,10); w.reg(cb(9))=1; test(Vacant);
    assert(a.freeBanks==7 && a.bank[0]==8 && a.bank[1]==7);
    for (unsigned i=3;i<=8;++i) w.reg(cb(i))=1;
    test(Capacity); assert(a.freeBanks==1 && a.bank[0]==2);
    w.reg(cb(2))=1; test(Capacity); assert(!a.freeBanks);
}

alignas(page) uint8_t ram[rpcBytes];
constexpr uint64_t rpcIo=0xffd00000;
PlrAudioLease receipt() {
    PlrAudioLease l{PLR_AUDIO_TAG,12,34,0xbc000000,0xbd001000,PlrAudioPdBytes,PlrAudioPoolBytes,3,3,31,0};
    l.crc=plrAudioCrc(&l);
    assert(valid(l));
    return l;
}
struct Proof {
    PlrAudioLease l=receipt();
    uint64_t generation=7,io=rpcIo;
    unsigned checks=0,pages=0,reject=UINT32_MAX,revoke=UINT32_MAX;
    unsigned vmA=22,vmB=37;
    uint16_t ids[4]={0x1004,0x1084,0x1044,0x1064};
    bool (*walk)(uint64_t,uint64_t)=nullptr;
    static Proof *live;
    static bool current(const RpcGrant &g) {
        assert(live);
        return ++live->checks!=live->revoke && live->l.key==g.key && live->l.epoch==g.epoch;
    }
    static void unexpected(const void *,size_t) { std::abort(); }
    static bool heap(void *p,uint64_t g,uint64_t h,unsigned n,uint32_t a,uint32_t b) {
        return p && p==live && live->generation==g && h==live->l.heap &&
               n==3u*1024*1024 && a==live->vmA && b==live->vmB;
    }
    static bool routes(void *p,uint64_t g,const uint16_t *s,unsigned n) {
        return p && p==live && g==live->generation && n==4 && !std::memcmp(s,live->ids,8);
    }
    static bool translate(void *p,uint64_t g,const uint8_t *cpu,uint64_t io,uint64_t pa) {
        assert(p && p==live && live->pages<195);
        const unsigned i=live->pages++,offset=i*page;
        return g==live->generation && cpu==ram+offset && io==live->io+offset &&
               pa==plrAudioRpcBase(&live->l)+offset && i!=live->reject && (!live->walk || live->walk(io,pa));
    }
    Binding binding() {
        return {{l.epoch,l.key,l.heap,plrAudioRpcBase(&l),rpcTag|io,ram,rpcBytes,current,unexpected,unexpected},
                generation,this,heap,translate,routes};
    }
    void run(const Binding *b,bool success) {
        pages=checks=0; live=this;
        __atomic_store_n(&owner,b,__ATOMIC_RELEASE);
        RpcGrant out=binding().grant;
        assert(acquireRpc(l,out)==success);
        __atomic_store_n(&owner,static_cast<const Binding *>(nullptr),__ATOMIC_RELEASE);
        live=nullptr;
        if (success) {
            assert(pages==195 && checks==2 && out.iova==(rpcTag|io) && out.physical==plrAudioRpcBase(&l));
            assert(out.base==ram && out.bytes==rpcBytes && out.current==current && out.clean && out.invalidate);
        } else {
            assert(!out.base && !out.iova && !out.physical && !out.epoch && !out.key && !out.heap &&
                   !out.bytes && !out.current && !out.clean && !out.invalidate);
        }
    }
};
Proof *Proof::live;
void grants() {
    Proof f;
    auto b=f.binding();
    f.run(nullptr,false);
    f.run(&b,true);
    for (unsigned i=0;i<195;++i) {
        f.reject=i; f.run(&b,false);
        assert(f.pages==i+1 && f.checks==1);
    }
    f.reject=UINT32_MAX;
    f.revoke=1; f.run(&b,false); assert(!f.pages);
    f.revoke=2; f.run(&b,false); assert(f.pages==195);
    f.revoke=UINT32_MAX;
    f.vmA=37; f.run(&b,false); f.vmA=22;
    f.vmB=22; f.run(&b,false); f.vmB=37;
    for (auto &v:f.ids) { v^=1; f.run(&b,false); v^=1; }
    auto reject=[&](auto edit) { auto bad=b; edit(bad); f.run(&bad,false); };
    reject([](Binding &x){ x.cookie=nullptr; });
    reject([](Binding &x){ x.generation=0; });
    reject([](Binding &x){ ++x.generation; });
    reject([](Binding &x){ x.ownsHeap=nullptr; });
    reject([](Binding &x){ x.routes=nullptr; });
    reject([](Binding &x){ x.translate=nullptr; });
    reject([](Binding &x){ ++x.grant.epoch; });
    reject([](Binding &x){ ++x.grant.key; });
    reject([](Binding &x){ x.grant.heap+=page; });
    reject([](Binding &x){ x.grant.physical+=page; });
    reject([](Binding &x){ x.grant.bytes+=page; });
    reject([](Binding &x){ --x.grant.bytes; });
    reject([](Binding &x){ x.grant.base=nullptr; });
    reject([](Binding &x){ ++x.grant.base; });
    reject([](Binding &x){ x.grant.base=reinterpret_cast<uint8_t *>(UINTPTR_MAX-page+1); });
    reject([](Binding &x){ x.grant.clean=nullptr; });
    reject([](Binding &x){ x.grant.invalidate=nullptr; });
    reject([](Binding &x){ x.grant.current=nullptr; });
    for (uint64_t addr:{rpcIo,pcmTag|rpcIo,rpcTag,rpcTag|(rpcIo+1),rpcTag|(rpcIo+page),
                        rpcTag|pcmTag|rpcIo,rpcTag|((uint64_t(1)<<32)-rpcBytes+page)}) {
        reject([&](Binding &x){ x.grant.iova=addr; });
    }
    f.io=(uint64_t(1)<<32)-rpcBytes;
    b=f.binding(); f.run(&b,true);
    // A new valid boot receipt still cannot consume an older grant.
    ++f.l.epoch; f.l.crc=plrAudioCrc(&f.l);
    f.run(&b,false); b=f.binding(); f.run(&b,true);
    f.l.crc^=1; f.run(&b,false);
    f.l.flags^=PlrAudioClean; f.l.crc=plrAudioCrc(&f.l); f.run(&b,false);
    f.run(nullptr,false);
}
#ifdef PLR_DOMAIN_LOCAL
// The two table pools are C++ arrays. Physical and IOVA values here only index
// the fixture and are not allocated or proposed as live board addresses.
struct Tables {
    alignas(page) uint64_t entries[3*512];
    ArmSmmu4KConfig cfg;
    ArmSmmu4KRange range;
    ArmSmmu4KResult built;
    ArmSmmu4KTableMemory backing;
    ArmSmmu4KTableIo io;
    unsigned char seen[3];
    ArmSmmu4KAuditRegion region;
    ArmSmmu4KTableAuditResult audit;
    ArmSmmu4KStatus check() {
        return ArmSmmu4KAuditTables(&io,&cfg,&built,&region,built.root_physical,&audit);
    }
    void build(uint64_t ioBase,uint64_t pa,unsigned bytes) {
        cfg={32,36,pa+bytes,bytes/page};
        range={ioBase,pa,bytes,ArmSmmu4KRead|ArmSmmu4KWrite,1,3};
        // The split reserves exactly three pages. Invalid geometry or an alias
        // must leave the existing buffer untouched.
        for (auto &e:entries) e=UINT64_MAX;
        auto attempt=[&](const ArmSmmu4KRange &r,unsigned cap) {
            auto result=ArmSmmu4KBuild(&cfg,&r,1,entries,cap,&built);
            assert(!built.table_pages && !built.leaf_pages);
            for (auto e:entries) assert(e==UINT64_MAX);
            return result;
        };
        assert(attempt(range,2)==ArmSmmu4KCapacity);
        auto bad=range;
        bad.physical+=page;
        assert(attempt(bad,3)==ArmSmmu4KOverlap);
        bad=range; bad.iova=(1u<<21)-page;
        assert(attempt(bad,3)==ArmSmmu4KCapacity);
        assert(ArmSmmu4KBuild(&cfg,&range,1,entries,3,&built)==ArmSmmu4KSuccess);
        assert(built.leaf_pages==bytes/page && built.table_pages==3 && built.start_level==1);
        backing={1,{{entries,cfg.table_physical,3},{}}};
        assert(!ArmSmmu4KBindTableMemory(&backing,&io));
        region={&range,1,3,1536,seen,sizeof(seen)};
        assert(!check() && audit.complete && audit.descriptor_reads==1536 && audit.leaf_pages==bytes/page);
        --region.read_budget;
        assert(check()==ArmSmmu4KBudget && !audit.complete);
        ++region.read_budget;
        uint64_t discarded=0;
        assert(io.read_descriptor(io.cookie,cfg.table_physical+3*page,&discarded));
    }
    // Independent TTBR0 walk using the pinned physical descriptor reader.
    uint64_t leaf(uint64_t va,size_t &index) const {
        uint64_t base=built.root_physical,desc=0;
        for (auto shift:{30,21,12}) {
            const uint64_t at=base+((va>>shift)&511)*8;
            assert(!io.read_descriptor(io.cookie,at,&desc));
            index=(at-cfg.table_physical)/8;
            assert(index<1536);
            if ((desc&3)!=3) return UINT64_MAX;
            base=desc&0x0000fffffffff000ULL;
        }
        return base;
    }
    void corrupt(Proof *f) {
        Binding b{};
        if (f) { b=f->binding(); f->run(&b,true); }
        for (unsigned off=0;off<range.bytes;off+=page) {
            size_t idx=0;
            assert(leaf(range.iova+off,idx)==range.physical+off);
            const uint64_t saved=entries[idx];
            entries[idx]^=page;
            assert(check()==ArmSmmu4KStateMismatch && !audit.complete && audit.iova==range.iova+off);
            if (f) { f->run(&b,false); assert(f->pages==off/page+1); }
            entries[idx]=0;
            assert(check()==ArmSmmu4KStateMismatch && !audit.complete);
            entries[idx]=saved;
        }
        size_t extra=0;
        assert(leaf(range.iova+range.bytes,extra)==UINT64_MAX && !entries[extra]);
        entries[extra]=entries[extra-1];
        assert(check()==ArmSmmu4KStateMismatch && !audit.complete);
        entries[extra]=0;
        entries[extra-1]^=1ULL<<54; // An altered execute permission must fail even with the same PA.
        assert(check()==ArmSmmu4KStateMismatch && !audit.complete);
        entries[extra-1]^=1ULL<<54;
        assert(!check() && audit.complete);
        if (f) f->run(&b,true);
    }
} rpc,pcm;

void observe(Tables &t,unsigned d,bool ex) {
    w.reset(ex);
    Inventory inv{};
    assert(inspect(w,inv)==Vacant);
    unsigned bank=inv.bank[d], base=cb(bank);
    ArmSmmu4KIo io{&w,mapBytes,
        [](void *p,size_t at,uint32_t *v) {
            assert(p==&w && at<mapBytes); *v=w.read(at); return 0;
        },
        [](void *p,size_t at,uint64_t *v) {
            assert(p==&w && at<=mapBytes-8 && !(at&7));
            std::memcpy(v,&w.reg(at),8); return 0;
        },
        [](void *,size_t,uint32_t)->int { std::abort(); },
        [](void *,size_t,uint64_t)->int { std::abort(); },
        [](void *p) { assert(p==&w); __atomic_thread_fence(__ATOMIC_SEQ_CST); return 0; }
    };
    ArmSmmu4KStreamState state{};
    state.count=4; state.bank=bank; state.id0=w.reg(0x20); state.scr0=w.reg(0);
    for (unsigned i=0;i<4;++i) state.streams[i]={inv.exact[d*4+i],sid[d][i]};
    ArmSmmu4KStreamResult result{};
    auto preflight=[&](ArmSmmu4KStatus wanted) {
        assert(ArmSmmu4KCheckFaultedStreams(&io,state.streams,4,bank,&result)==wanted);
        assert(!result.writes);
    };
    preflight(ArmSmmu4KSuccess);
    assert(result.streams_verified==4);
    w.route(15,0x1700,bank); preflight(ArmSmmu4KBusy);
    w.route(15,sid[d][0],4,0x80); preflight(ArmSmmu4KOverlap);
    w.route(15,sid[1-d][0],4,0x80); preflight(ArmSmmu4KSuccess);
    w.reg(0x48)=2; preflight(ArmSmmu4KFault); w.reg(0x48)=0;
    w.reg(0)^=1024; preflight(ArmSmmu4KStateMismatch); w.reg(0)^=1024;
    ArmSmmu4KContextConfig ctx{&t.cfg,nullptr,&t.built,nullptr,state.id0,w.reg(0x28),bank+1,1,0,0,0};
    ArmSmmu4KContextImage img{};
    assert(!ArmSmmu4KEncodeContext(&ctx,&img));
    // Seed the RAM window directly, with a library-encoded register image.
    w.reg(page+4*bank)=img.cbar; w.reg(page+0x800+4*bank)=img.cba2r;
    w.reg(base)=img.sctlr; w.reg(base+0x10)=img.tcr2; w.reg(base+0x30)=img.tcr;
    std::memcpy(&w.reg(base+0x20),&img.ttbr0,8);
    std::memcpy(&w.reg(base+0x28),&img.ttbr1,8);
    w.reg(base+0x38)=img.mair0; w.reg(base+0x3c)=img.mair1;
    state.attempted=state.attached=1;
    for (unsigned i=0;i<4;++i) w.route(state.streams[i].slot,state.streams[i].sid,bank);
    ArmSmmu4KAuditConfig config{t.io,&t.region,nullptr};
    ArmSmmu4KAuditResult readback{};
    auto audit=[&](ArmSmmu4KStatus wanted) {
        assert(ArmSmmu4KObserveAuditedContext(&io,bank,&ctx,&config,&readback)==wanted);
        assert(!readback.before.writes && !readback.after.writes);
        assert(bool(readback.complete)==(wanted==ArmSmmu4KSuccess));
    };
    auto streams=[&](ArmSmmu4KStatus wanted) {
        assert(ArmSmmu4KObserveStreams(&io,&state,&ctx,&result)==wanted);
        assert(!result.writes && !result.context.writes);
    };
    streams(ArmSmmu4KSuccess); audit(ArmSmmu4KSuccess);
    assert(readback.lower.descriptor_reads==1536 && readback.lower.leaf_pages==t.range.bytes/page);
    w.reg(base+0x58)=2; streams(ArmSmmu4KFault); audit(ArmSmmu4KFault); w.reg(base+0x58)=0;
    w.reg(base+0x20)^=page; audit(ArmSmmu4KStateMismatch); w.reg(base+0x20)^=page;
    w.pass=0; w.drift=base+0x30; audit(ArmSmmu4KStateMismatch);
    assert(readback.lower.complete); w.drift=UINT32_MAX;
    for (unsigned i=0;i<4;++i) {
        unsigned at=0xc00+4*state.streams[i].slot;
        w.reg(at)^=1; streams(ArmSmmu4KStateMismatch); w.reg(at)^=1;
    }
    streams(ArmSmmu4KSuccess); audit(ArmSmmu4KSuccess);
}

void local() {
    Proof f;
    uint64_t start=plrAudioRpcBase(&f.l);
    assert(start+rpcBytes+3*page<=start+PlrAudioPcmOffset);
    assert(start+PlrAudioPcmOffset+pcmBytes+3*page<=f.l.pool+f.l.poolBytes);
    rpc.build(rpcIo,start,rpcBytes);
    pcm.build(0x18000000,start+PlrAudioPcmOffset,pcmBytes);
    f.walk=[](uint64_t va,uint64_t pa) { size_t idx; return rpc.leaf(va,idx)==pa; };
    rpc.corrupt(&f); pcm.corrupt(nullptr);
    for (bool ex:{false,true}) { observe(rpc,0,ex); observe(pcm,1,ex); }
    puts("PASS pinned C11 + ArmSmmu4K RAM: 195 RPC + 3 PCM leaves, 198 wrong + 198 absent, 4 context/stream pairs, zero register writes");
}
#endif
}

#ifdef PLR_DOMAIN_WINDOW
static unsigned opens,reads,records;
static bool available;
bool Ace6tIoWindow::open(uint32_t address,uint32_t length) {
    assert(address==0x15000000 && length==0x100000);
    ++opens;
    return available;
}
uint32_t Ace6tIoWindow::read(uint32_t at) {
    assert(available && opens==1);
    ++reads;
    return w.read(at);
}
static void IOLog(const char *format,unsigned state,unsigned slots,unsigned banks,unsigned freeSlots,
                  unsigned freeBanks,unsigned rpcHits,unsigned pcmHits) {
    assert(std::strstr(format,"PLR adomain v1 ") && std::strstr(format," owner=0"));
    ++records;
    if (!available) {
        assert(state==Unavailable && !(slots|banks|freeSlots|freeBanks|rpcHits|pcmHits));
    } else {
        assert(state==Vacant && slots==16 && banks==12 && freeSlots==16 && freeBanks==9);
        assert(!rpcHits && !pcmHits);
    }
}
static void oneSurvey(bool ok) {
    available=ok;
    w.reset(true);
    Proof f;
    auto invalid=f.l;
    invalid.crc^=1;
    surveyRpc(invalid);
    auto b=f.binding();
    __atomic_store_n(&owner,&b,__ATOMIC_RELEASE);
    surveyRpc(f.l);
    __atomic_store_n(&owner,static_cast<const Binding *>(nullptr),__ATOMIC_RELEASE);
    assert(!opens && !reads && !records);
    surveyRpc(f.l);
    assert(opens==1 && records==1 && reads==(ok?90u:0u));
    available=!ok;
    for (unsigned i=0;i<100;++i) f.run(nullptr,false);
    assert(opens==1 && records==1 && reads==(ok?90u:0u));
    printf("PASS host-only survey branch: open=%u records=%u reads=%u, 100 retries without grant\n",
           unsigned(ok),records,reads);
}
#endif

int main(int argc,char **argv) {
#ifdef PLR_DOMAIN_WINDOW
    assert(argc==2);
    oneSurvey(argv[1][0]=='1');
    return 0;
#else
    (void)argc; (void)argv;
#endif
    surveys(false);
    surveys(true);
    grants();
    puts("PASS host grant: legacy/EXIDS, 90 drift sites, occupied masks, capacity, VMIDs, owner/epoch, 195 page refusals");
#ifdef PLR_DOMAIN_LOCAL
    local();
#endif
}
