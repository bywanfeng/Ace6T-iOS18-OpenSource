// SPDX-License-Identifier: BSD-2-Clause-Patent
// Same host shim and complete pixel checks as R60. No device I/O.
#include "DisplayFixture.inc"

namespace {
using Arena=Ace6tA829TableArena;
constexpr uint64_t baseVA=0x80000000, basePA=0x108000000;
constexpr bool prior=bool(PRIOR);
uint64_t add(Ace6tA829Buffers &buf,unsigned index,unsigned storage,bool fast,unsigned count=1) {
    uint64_t id=0;
    auto *memory=new IOMemoryDescriptor(basePA+storage*4096,count*4096,1);
    assert(!buf.adopt(memory,true,&id));
    assert(!buf.map(id,baseVA+index*4096,ArmSmmu4KRead));
    select(buf.find(id),fast);
    return id;
}
void drop(Ace6tA829Buffers &buf,uint64_t id) {
    buf.unmap(id);
    assert(!buf.release(id));
}
void fail(Ace6tA829Buffers &buf) {
    bool changed=true;
    Arena *out=nullptr;
    failAllocation=2*sizeof(ArmSmmu4KRange);
    assert(buf.syncTables(nullptr,0,&out,&changed)==kIOReturnNoMemory);
    assert(!changed && !out && !failAllocation);
}
Arena *sync(Ace6tA829Buffers &buf, bool expected) {
    Arena *out=nullptr;
    bool changed=!expected;
    assert(!buf.syncTables(nullptr,0,&out,&changed) && out && changed==expected);
    return out;
}
uint64_t mapped(Arena *arena,unsigned page) {
    return arena->table().walkHardware(baseVA+page*4096,lookup,nullptr)&0x0000fffffffff000ull;
}
// Mode 0 removes a buffer. 1 replaces its backing. 2 adds a buffer.
// 3 is a control with no successful change before cancellation.
void incremental(unsigned mode,bool fast,bool retry) {
    Ace6tA829Buffers buf;
    auto first=add(buf,0,0,fast);
    add(buf,1,1,fast);
    auto *live=sync(buf,true);
    sync(buf,false)->release();
    if(mode<2) drop(buf,first);
    auto later=add(buf,3,3,fast,2);
    // The pending list is LIFO. Commit these changes before failing later.
    if(mode==1) add(buf,0,2,fast);
    if(mode==2) add(buf,2,2,fast);
    fail(buf);
    fail(buf);
    if(!retry) drop(buf,later);
    auto *next=sync(buf,retry || (!prior && mode!=3));
    assert(next==live);
    assert(mapped(next,0)==(mode==0?0:(mode==1?basePA+8192:basePA)));
    assert(mapped(next,1)==basePA+4096);
    assert(mapped(next,2)==(mode==2?basePA+8192:0));
    assert(mapped(next,3)==(retry?basePA+12288:0));
    assert(buf.mappedPages()==unsigned(1+(mode!=0)+(mode==2)+2*retry));
    sync(buf,false)->release(); // consume the successful change exactly once
    next->release(); live->release(); buf.releaseAll(); cleanState();
}
void initial(bool fast, bool cancelFirst) {
    Ace6tA829Buffers buf;
    auto first=add(buf,0,0,fast);
    auto later=add(buf,1,1,fast,2);
    fail(buf);
    assert(buf.find(first)->inTable==prior && buf.find(first)->pendingMap!=prior);
    assert(buf.find(later)->pendingMap && !buf.find(later)->inTable);
    drop(buf,cancelFirst?first:later);
    auto *live=sync(buf,true);
    assert(mapped(live,0)==(cancelFirst?0:basePA));
    assert(mapped(live,1)==(cancelFirst?basePA+4096:0));
    sync(buf,false)->release(); live->release();
    buf.releaseAll(); cleanState();
}
}
int main() {
    for(bool fast:{false,true}) for (bool retry:{false,true}) {
        for(unsigned mode=0;mode<4;++mode) incremental(mode,fast,retry);
        initial(fast,retry);
    }
    referencePixels();
    printf("PASS 20 retry cases, dirty dropped on cancellation=%d stale initial state=%d\n",
           int(prior),int(prior));
}
