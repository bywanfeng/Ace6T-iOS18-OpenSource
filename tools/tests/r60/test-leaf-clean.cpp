// SPDX-License-Identifier: BSD-2-Clause-Patent
// Simulated descriptors and cache maintenance, real staged page-table/buffer algorithms.
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <array>
#include <map>
#include <vector>
#include "PlrA829.hpp"
#include "PlrDisplay.hpp"

using IOByteCount=uint64_t;
using IOOptionBits=unsigned;
using IODirection=unsigned;
using IOReturn=int;
using ppnum_t=unsigned;
using task_t=void *;
enum { kIODirectionOut=1, kIODirectionInOut=3, kIOMemoryMapperNone=4, kIOMemoryPersistent=8,
       kIOMemoryPhysicallyContiguous=16, kIOMapCopybackCache=32, VM_MEM_NOT_CACHEABLE=2,
       kIOReturnSuccess=0,kIOReturnBadArgument=1,kIOReturnNoMemory=3,kIOReturnBusy=4,kIOReturnNoSpace=5 };
task_t kernel_task=nullptr;
extern "C" { uint64_t gPhysBase=0x80000000ull,gPhysSize=0x40000000ull; }
extern "C" unsigned pmap_cache_attributes(ppnum_t pn) {return pn&1?0:VM_MEM_NOT_CACHEABLE;}
static std::map<void*,size_t> allocs;
static size_t failAllocation;
static void *IOMalloc(size_t n) {
    if(n==failAllocation) {failAllocation=0;return nullptr;}
    auto *a=std::malloc(n);
    assert(a && allocs.emplace(a,n).second);
    return a;
}
static void IOFree(void *a,size_t n) {
    assert(allocs.at(a)==n);
    allocs.erase(a);
    std::free(a);
}
static unsigned descriptors=0,prepares=0,completes=0,cleaned=0,barriers=0;
static uint64_t nextTable=0x1000000;
struct Table {
    uint64_t phys;
    uint8_t *cpu;
    std::array<uint8_t,4096> visible{};
};
static std::map<uintptr_t,Table> tables;
static void hostClean(uintptr_t p) {
    auto &t=tables.at(p&~uintptr_t(4095));
    assert(!(p&63));
    const size_t at=p&4095;
    std::memcpy(t.visible.data()+at,t.cpu+at,64);
    ++cleaned;
}
static void hostBarrier() {
    for(auto &p:tables)
        assert(!std::memcmp(p.second.visible.data(),p.second.cpu,4096));
    ++barriers;
}
static uint64_t *lookup(void *,uint64_t pa) {
    for(auto &kv:tables)if(kv.second.phys==pa)return reinterpret_cast<uint64_t *>(kv.second.cpu);
    return nullptr;
}
struct IOMemoryMap {void release(){assert(false);}};
#define OSSafeReleaseNULL(p) do {if(p){(p)->release();(p)=nullptr;}}while(false)
#define IOLog(...) ((void)0)
struct IOMemoryDescriptor {
    uint64_t base, bytes, pagesPerRun;
    unsigned direction;
    bool wired=false, reject=false;
    IOMemoryDescriptor(uint64_t b,uint64_t n,uint64_t span,unsigned dir=kIODirectionOut):
        base(b),bytes(n),pagesPerRun(span),direction(dir) {++descriptors;}
    virtual ~IOMemoryDescriptor(){assert(!wired);--descriptors;}
    IOReturn prepare(){if(reject)return kIOReturnNoMemory;assert(!wired);++prepares;wired=true;return 0;}
    void complete(){assert(wired);++completes;wired=false;}
    void release(){delete this;}
    uint64_t getLength() const{return bytes;}
    unsigned getDirection() const{return direction;}
    uint64_t getPhysicalSegment(uint64_t offset,uint64_t *span,unsigned options) const {
        assert(wired && offset<bytes && options==kIOMemoryMapperNone);
        const uint64_t run=pagesPerRun*4096;
        *span=std::min(bytes-offset,run-offset%run);
        return base+offset+(offset/run)*4096;
    }
    static IOMemoryDescriptor *withAddressRange(uint64_t,uint64_t,unsigned,task_t){
        assert(false);return nullptr;
    }
};
struct IOBufferMemoryDescriptor: IOMemoryDescriptor {
    uint8_t *cpu=nullptr;
    explicit IOBufferMemoryDescriptor(uint64_t n):IOMemoryDescriptor(nextTable,n,n/4096,kIODirectionInOut) {
        void *p=nullptr;
        assert(!(n&4095) && !posix_memalign(&p,4096,n));
        cpu=static_cast<uint8_t *>(p);
        memset(cpu,0xa5,n);
        nextTable+=n;
        for(size_t i=0;i<n;i+=4096) {
            auto pair=tables.emplace(uintptr_t(cpu+i),Table{base+i,cpu+i,{}});
            assert(pair.second);
            pair.first->second.visible.fill(0xa5); // unwritten slab pages start coherent
        }
    }
    ~IOBufferMemoryDescriptor() override {
        for(size_t i=0;i<bytes;i+=4096)assert(tables.erase(uintptr_t(cpu+i))==1);
        free(cpu);
    }
    void *getBytesNoCopy(){return cpu;}
    static IOBufferMemoryDescriptor *inTaskWithOptions(task_t,unsigned,uint64_t n,uint64_t){
        return new IOBufferMemoryDescriptor(n);
    }
    static IOBufferMemoryDescriptor *inTaskWithPhysicalMask(task_t,unsigned,uint64_t,uint64_t){
        assert(false);return nullptr;
    }
};
#include "HostBuffers.h"
static_assert(sizeof(Ace6tA829Buffers::Buffer)==160);
static_assert(__builtin_offsetof(Ace6tA829Buffers::Buffer,leases)==64);
constexpr size_t bytes=plr2d::page(5376ull*2796);
constexpr size_t pages=bytes/4096;
static_assert(pages==3670);
constexpr auto source=plr2d::source;
static void cleanState(){
    assert(!descriptors && prepares==completes && tables.empty() && allocs.empty() && !failAllocation);
}
static void select(Ace6tA829Buffers::Buffer *bo,bool enabled) {
    assert(bo && bo->imported && bo->permissions==ArmSmmu4KRead);
#ifdef CANDIDATE
    assert(!bo->presenterRead);
    bo->presenterRead=enabled;
#endif
}
static void cycle(unsigned run,bool privateSource,bool mixed) {
    Ace6tA829Buffers context;
    uint64_t last=0;
    for(unsigned generation=0;generation<3;++generation) {
        // Reuse the same GPU VA, but alternate the original descriptor/PFNs.
        const uint64_t base=(mixed?gPhysBase:0x180000000ull)+(generation%2)*0x4000000ull;
        auto *memory=new IOMemoryDescriptor(base,bytes,run);
        uint64_t handle=0;
        assert(context.adopt(memory,true,&handle)==0 && handle>last);
        assert(!context.find(last));
        last=handle;
        assert(context.map(handle,source,ArmSmmu4KRead|ArmSmmu4KWrite)==0);
        auto *bo=context.find(handle);
        select(bo,privateSource);
        assert(context.mappedPages()==pages);
        Ace6tA829TableArena *arena=nullptr;
        bool changed=false;
        cleaned=barriers=0;
        assert(context.syncTables(nullptr,0,&arena,&changed)==0 && changed);
        const unsigned mapLines=cleaned;
        if(generation)assert(barriers==1);
        auto &table=arena->table();
        assert(table.leafPages()==pages && bo->inTable && !bo->pendingMap);
        const unsigned count=unsigned(bo->segmentCount);
        assert(context.release(handle)==kIOReturnBusy);
        assert(context.map(handle,source,ArmSmmu4KRead)==kIOReturnBadArgument);
        assert(!table.walkHardware(source-4096,lookup,nullptr));
        assert(!table.walkHardware(source+bytes,lookup,nullptr));
        for(size_t i=0;i<pages;++i) {
            uint64_t span=0;
            const auto pa=memory->getPhysicalSegment(i*4096,&span,kIOMemoryMapperNone);
            const auto pte=table.walkHardware(source+i*4096,lookup,nullptr);
            assert((pte&0x0000fffffffff000ull)==pa);
            assert(((pte>>8)&3)==3 && ((pte>>6)&3)==3 && (pte&3)==3 && (pte>>53)==3);
            assert(bool(pte&4)==(mixed && !pmap_cache_attributes(unsigned(pa>>12))));
        }
        // A duplicate submit keeps the same arena. No stale unmap or table clean.
        Ace6tA829TableArena *again=nullptr;
        assert(context.syncTables(nullptr,0,&again,&changed)==0 && !changed && again==arena);
        again->release();
        assert(cleaned==mapLines);
        cleaned=barriers=0;
        context.unmap(handle);
        const unsigned unmapLines=cleaned;
        assert(barriers==1 && !table.leafPages() && !context.mappedPages());
        for(size_t i=0;i<pages;++i)assert(!table.walkHardware(source+i*4096,lookup,nullptr));
        assert(context.release(handle)==0 && !context.find(handle));
        assert(context.release(handle)==kIOReturnBadArgument);
        assert(context.syncTables(nullptr,0,&again,&changed)==0 && changed && again==arena);
        again->release();
        arena->release();
        if(generation==1)
            printf("{\"private\":%u,\"run_pages\":%u,\"segments\":%u,\"map_lines\":%u,\"unmap_lines\":%u,\"mixed\":%u}\n",
                   unsigned(privateSource),run,count,mapLines,unmapLines,unsigned(mixed));
    }
    context.releaseAll();
    cleanState();
}

static void failures() {
    Ace6tA829Buffers c;
    uint64_t id=0;
    auto *bad=new IOMemoryDescriptor(0x100000000ull,4096,1);
    bad->reject=true;
    assert(c.adopt(bad,true,&id)==kIOReturnNoMemory && !id);
    failAllocation=sizeof(Ace6tA829Buffers::Buffer);
    assert(c.adopt(new IOMemoryDescriptor(0x100000000ull,4096,1),true,&id)==kIOReturnNoMemory && !id);
    cleanState();
    for(uint64_t base:std::array<uint64_t,3>{0,1,1ull<<36}) {
        assert(!c.adopt(new IOMemoryDescriptor(base,4096,1),true,&id));
        assert(c.map(id,source+1,ArmSmmu4KRead)==kIOReturnBadArgument);
        assert(c.map(id,source,ArmSmmu4KWrite)==kIOReturnBadArgument);
        assert(!c.map(id,source,ArmSmmu4KRead));
        select(c.find(id),true);
        Ace6tA829TableArena *arena=nullptr;
        bool changed=true;
        assert(c.syncTables(nullptr,0,&arena,&changed)==kIOReturnBadArgument && !arena && !changed);
        c.unmap(id);
        assert(!c.release(id));
        c.releaseAll();
        cleanState();
    }
    assert(!c.adopt(new IOMemoryDescriptor(0x100000000ull,bytes,1),true,&id));
    assert(!c.map(id,source,ArmSmmu4KRead));
    select(c.find(id),true);
    Ace6tA829TableArena *arena=nullptr;
    bool changed=false;
    failAllocation=pages*sizeof(ArmSmmu4KRange);
    assert(c.syncTables(nullptr,0,&arena,&changed)==kIOReturnNoMemory && !arena);
    assert(!c.syncTables(nullptr,0,&arena,&changed) && changed);
    auto &table=arena->table();
    // A later invalid range must roll back all earlier PFN reservations.
    ArmSmmu4KRange list[]={{0,0x180000000ull,4096,1,0,3},{4096,0x100000000ull,4096,1,1,3}};
    auto map=[&](size_t count) {
#ifdef CANDIDATE
        return table.mapRanges(list,count,plr2d::bounce,1,true,true);
#else
        return table.mapRanges(list,count,plr2d::bounce,1,true);
#endif
    };
    assert(map(2)==ArmSmmu4KOverlap && !table.walkHardware(plr2d::bounce,lookup,nullptr));
    list[0].writeback=1;
    list[1].physical=table.rootPhysical();
    assert(map(2)==ArmSmmu4KOverlap && table.leafPages()==pages);
    list[1].physical=0x1a0000000ull;
    list[1].iova=0;
    assert(map(2)==ArmSmmu4KOverlap);
    list[1].iova=8192;
    assert(map(2)==ArmSmmu4KSuccess);
    assert(!table.walkHardware(plr2d::bounce+4096,lookup,nullptr));
    assert(map(2)==ArmSmmu4KOverlap);
#ifdef CANDIDATE
    table.unmapRanges(list,2,plr2d::bounce,true);
#else
    table.unmapRanges(list,2,plr2d::bounce);
#endif
    assert(table.leafPages()==pages);
    // Lost-fence model: no unmap/release while the context can still run.
    assert(c.find(id)->memory->wired && c.release(id)==kIOReturnBusy);
    arena->release();
    // Only the simulated reset authorises teardown.
    c.releaseAll();
    cleanState();
}
static void pixels(plrtouch::Layout layout) {
    const unsigned srcRow=1344,gpuRow=plr2d::pitch(layout.panelW)/4,dstRow=layout.panelW+4;
    constexpr uint32_t guard=0x11223344;
    std::vector<uint32_t> src(srcRow*layout.viewH,guard),gpu(gpuRow*layout.panelH,guard),out(dstRow*layout.panelH,guard);
    for(unsigned y=0;y<layout.viewH;++y)for(unsigned x=0;x<layout.viewW;++x)
        src[srcRow*y+x]=((x*1993u+y*5347u)&0xffffffu)|((x&255u)<<24);
    for(unsigned y=0;y<layout.panelH;++y)for(unsigned x=0;x<layout.panelW;++x){
        const unsigned sx=(2*x+1)*layout.viewW/(2*layout.panelW);
        const unsigned sy=(2*y+1)*layout.viewH/(2*layout.panelH);
        gpu[gpuRow*y+x]=src[srcRow*sy+sx];
    }
    auto surface=[](auto &v,unsigned row,unsigned width,unsigned height) {
        return plrdisplay::Surface{uintptr_t(v.data()),v.size()*4,row*4,width,height};
    };
    const auto a=surface(src,srcRow,layout.viewW,layout.viewH);
    const auto b=surface(gpu,gpuRow,layout.panelW,layout.panelH);
    const auto c=surface(out,dstRow,layout.panelW,layout.panelH);
    assert(plrdisplay::checkScaled(b,a));
    gpu[0]=0x00ffffffu;
    assert(!plrdisplay::checkScaled(b,a));
    gpu[0]=src[0];
    plrdisplay::copyScaled(c,b);
    for(unsigned y=0;y<layout.panelH;++y)for(unsigned x=0;x<dstRow;++x)
        assert(out[dstRow*y+x]==(x<layout.panelW?(gpu[gpuRow*y+x]|0xff000000u):guard));
}
int main() {
    cycle(pages,true,false);
    cycle(16,true,false);
    cycle(3,true,false);
    cycle(1,true,false);
    cycle(pages,true,true);
    cycle(1,false,false);
    failures();
    pixels(plrdisplay::geometry);
    pixels(plrdisplay::reduced);
}
