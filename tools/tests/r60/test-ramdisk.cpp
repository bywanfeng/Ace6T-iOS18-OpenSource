// SPDX-License-Identifier: BSD-2-Clause-Patent
// Local replay of the PLR110 RAM block device, not an APFS or handset test.
#include <CommonCrypto/CommonDigest.h>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <random>
#include <thread>
#include <vector>
#include "PlrVolatileCore.hpp"
using namespace plrdata;
namespace {
struct Gate {
    std::mutex mutex;
    static inline thread_local bool owned=false;
    void lock() { assert(!owned);mutex.lock();owned=true; }
    bool try_lock() {
        assert(!owned);
        owned=mutex.try_lock();
        return owned;
    }
    void unlock() { assert(owned);owned=false;mutex.unlock(); }
};
struct Heap {
    static inline unsigned live=0, failAfter=~0u;
    static inline std::atomic<unsigned> pause{0};
    static void waitFor(unsigned value) {
        const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        while(pause!=value) {
            assert(std::chrono::steady_clock::now()<end);
            std::this_thread::yield();
        }
    }
    static void hook(unsigned operation) {
#ifndef PLR_R59_BASELINE
        assert(!Gate::owned);
#endif
        if(pause.compare_exchange_strong(operation,3)) waitFor(0);
    }
    static uint8_t *take() {
        hook(1);
        if (__atomic_load_n(&live,__ATOMIC_RELAXED)==failAfter) return nullptr;
        auto *p=static_cast<uint8_t *>(malloc(group));
        assert(p);
        memset(p,0xaa,group);
        __atomic_add_fetch(&live,1,__ATOMIC_RELAXED);
        return p;
    }
    static void drop(uint8_t *p) {
        hook(2);
        assert(__atomic_fetch_sub(&live,1,__ATOMIC_RELAXED));
        free(p);
    }
};
struct Extent { uint64_t blockStart, blockCount; };
struct Buffer {
    std::vector<uint8_t> b;
    size_t cutoff=SIZE_MAX;
    explicit Buffer(size_t n=MiB) : b(n) {}
    uint64_t readBytes(uint64_t pos,void *dst,uint64_t n) {
        assert(pos<=b.size() && n<=b.size()-pos);
        n=pos>=cutoff?0:std::min(n,cutoff-pos);
        memcpy(dst,b.data()+pos,n); return n;
    }
    uint64_t writeBytes(uint64_t pos,const void *src,uint64_t n) {
        assert(pos<=b.size() && n<=b.size()-pos);
        n=pos>=cutoff?0:std::min(n,cutoff-pos);
        memcpy(b.data()+pos,src,n); return n;
    }
};
int digest(const void *data,size_t n,uint8_t out[32]){
    return n<=UINT32_MAX && CC_SHA256(data,static_cast<CC_LONG>(n),out)!=nullptr;
}
struct Fixture {
    Disk<Heap> disk;
    Gate gate;
    plr_volatile_input in{};
    void *meta=nullptr, *scratch=nullptr;
    explicit Fixture(const std::vector<uint8_t> &seed) {
        assert(!posix_memalign(&meta,group,pointers));
        assert(!posix_memalign(&scratch,group,256*MiB));
        in.seed=seed.data(); in.seedBytes=seed.size();
        in.limit=PlrDataLimit::Sparse256MiB; in.pool=PlrDataPool::Reserved;
        in.table={static_cast<uint8_t*>(meta),pointers}; in.count=1;
        in.pieces[0]={static_cast<uint8_t*>(scratch),256*MiB};
#ifdef PLR_R59_BASELINE
        assert(disk.open(in,{digest,nullptr},bootWriteLimit)==Status::Ok);
#else
        assert(disk.open(in,{digest,nullptr},bootWriteLimit,true)==Status::Ok);
#endif
        assert(disk.matches(expectedUUID));
        assert(disk.snapshot().usedBytes==nonzero*page);
    }
    ~Fixture() {disk.close();assert(!Heap::live);free(scratch);free(meta);}
    Status io(Buffer &buf,bool wr,uint64_t address,size_t length,size_t *ack=nullptr,
              bool checkLock=true) {
        assert(!(address%sector) && !(length%sector));
        unsigned calls=0;
        Status completed=Status::Offline;
        auto done=[&](Status status,uint64_t n) {
            if(checkLock){assert(gate.try_lock());gate.unlock();}
            assert(++calls==1 && n<=length); completed=status;
            if(ack) *ack=n;
            else assert(status==Status::Ok && n==length);
        };
        auto st=disk.submit(gate,true,buf,!wr,wr,address/sector,length/sector,buf.b.size(),done);
        assert(calls==unsigned(st==Status::Ok));
        return calls?completed:st;
    }
};
constexpr size_t bad[]={0x4da89,0x46ee6,0x41b9d,0x4da90,0x412e8,0x4c4b7};
void replay(const std::vector<uint8_t>&seed){
    Fixture f(seed);
    Buffer b;
    for(size_t i:bad){
        assert(i*page>bootWriteLimit);
        memset(b.b.data(),int(i%251+1),page);
        assert(f.io(b,true,i*page,page)==Status::Ok);
    }
    for(size_t i:bad){
        assert(f.io(b,false,i*page,page)==Status::Ok);
        for(size_t j=0;j<page;++j)assert(b.b[j]==i%251+1);
    }
    // Inject a short descriptor, not a bad APFS checksum or a fake device log.
    size_t ack=~size_t(0);
    const size_t pos=bad[0]*page;
    memset(b.b.data(),0,2*page); b.cutoff=page+sector;
    assert(f.io(b,true,pos,2*page,&ack)==Status::ShortCopy);
    b.cutoff=SIZE_MAX;
    assert(f.io(b,false,pos,page)==Status::Ok);
#ifdef PLR_R59_BASELINE
    assert(ack==page+sector);
    for(size_t j=0;j<page;++j)assert(b.b[j]==0);
    puts("R59 host-only: six high offsets intact before injection; short write changed first page");
#else
    assert(ack==0 && f.disk.snapshot().shortCopies==1);
    auto fail=f.disk.refusal(2);
    assert(fail.cause==5 && fail.write==1 && fail.block==pos/sector && fail.blocks==2*page/sector);
    assert(fail.serial && !f.disk.refusal(0).cause && !f.disk.refusal(3).cause);
    b.cutoff=1;
    assert(f.io(b,false,pos,page,&ack)==Status::ShortCopy);
    b.cutoff=SIZE_MAX;
    assert(f.disk.refusal(2).serial==fail.serial);
    for(size_t j=0;j<page;++j)assert(b.b[j]==bad[0]%251+1);
    assert(f.io(b,true,logical-sector,2*sector)==Status::BadArgument);
    assert(f.io(b,true,logical,sector)==Status::BadArgument);
    assert(f.io(b,true,0,0)==Status::BadArgument);
    Buffer big(MiB+sector);
    assert(f.io(big,true,pos,MiB+sector)==Status::BadArgument);
    Extent range[]={{pos/sector,page/sector},{UINT64_MAX,2}};
    assert(f.disk.discard(f.gate,true,range,2)==Status::BadArgument);
    assert(f.disk.discard(f.gate,false,range,1)==Status::Offline);
    assert(f.io(b,false,pos,page)==Status::Ok);
    for(size_t j=0;j<page;++j)assert(b.b[j]==bad[0]%251+1);
    range[1]=range[0];
    assert(f.disk.discard(f.gate,true,range,2)==Status::Ok);
    assert(f.disk.recycling().pagesTrimmed==1 && f.disk.recycling().freePages==1);
    assert(f.io(b,false,pos,page)==Status::Ok);
    for(size_t j=0;j<page;++j)assert(!b.b[j]);
    assert(f.disk.snapshot().usedBytes==(nonzero+5)*page);
    memset(b.b.data(),0x83,sector);
    assert(f.io(b,true,logical-sector,sector)==Status::Ok);
    assert(f.io(b,false,logical-page,page)==Status::Ok);
    for(size_t j=0;j<page;++j)assert(b.b[j]==(j>=page-sector?0x83:0));
    assert(f.disk.recycling().freePages==0);
    puts("R60 host-only: six high offsets intact; short write atomic; boundary and duplicate discard passed");
#endif
}
#ifndef PLR_R59_BASELINE
// Exercise the exact 1 GiB ceiling, where one missing 4 KiB page matters.
void splitAtCap(Fixture &f,Buffer &b) {
    constexpr size_t region=logical-512*MiB;
    auto write=[&](size_t pos,size_t len,uint8_t value) {
        memset(b.b.data(),value,len);
        return f.io(b,true,pos,len);
    };
    auto check=[&](size_t pos,size_t len,uint8_t value) {
        assert(f.io(b,false,pos,len)==Status::Ok);
        for(size_t j=0;j<len;++j)assert(b.b[j]==value);
    };
    auto trim=[&](Extent *list,uint32_t count) {
        assert(f.disk.discard(f.gate,true,list,count)==Status::Ok);
    };
    auto reuse=[&](size_t released,size_t n=1) {
        assert(f.disk.snapshot().usedBytes==bootWriteLimit-page*n);
        check(released,n*page,0);
        assert(write(released-region,n*page,0x55)==Status::Ok);
        assert(f.disk.snapshot().usedBytes==bootWriteLimit);
    };
    const auto before=f.disk.recycling();
    const auto a=region/sector;
    Extent halves[]={{a,4},{a+4,4}};
    trim(halves,2);
    reuse(region);
    // Duplicate and out-of-order requests leave the first live sector intact.
    assert(write(region+page,page,0x47)==Status::Ok);
    Extent runs[]={{a+11,5},{a+9,4},{a+11,5},{a+8,1}};
    trim(runs,3);
    check(region+page,sector,0x47);
    check(region+page+sector,7*sector,0);
    assert(write(page,page,0x77)==Status::NoSpace);
    trim(runs+3,1);
    reuse(region+page);
    // One range straddles the boundary. The later overlapping pieces finish
    // both pages, with a repeated extent after one is already a hole.
    Extent cross[]={{a+20,8},{a+26,6},{a+26,6},{a+16,5}};
    trim(cross,4);
    reuse(region+2*page,2);
    assert(f.disk.recycling().splitTrim==before.splitTrim+4);
    assert(f.disk.recycling().pagesTrimmed==before.pagesTrimmed+4);
    assert(write(region+4*page,4*sector,0)==Status::Ok);
    assert(write(region+4*page+4*sector,4*sector,0)==Status::Ok);
    reuse(region+4*page);
    assert(write(region+5*page+2*sector,6*sector,0)==Status::Ok);
    assert(write(region+5*page,3*sector,0)==Status::Ok);
    reuse(region+5*page);
    // The first half of this request provisions a new page, the second
    // clears the last live bytes of another. NoSpace and short-copy failures
    // must change neither page. The final full transaction can swap at cap.
    constexpr size_t boundary=logical-1023*MiB;
    assert(write(boundary,page,0x45)==Status::Ok);
    auto swap=[&](size_t cut,Status desired){
        memset(b.b.data(),0x59,page/2);
        memset(b.b.data()+page/2,0,page/2);
        b.cutoff=cut;
        size_t ack=SIZE_MAX;
        assert(f.io(b,true,boundary-page/2,page,&ack)==desired);
        if(desired==Status::ShortCopy)assert(ack==0);
        b.cutoff=SIZE_MAX;
    };
    swap(SIZE_MAX,Status::NoSpace);
    check(boundary-page,page,0);
    check(boundary,page,0x45);
    assert(write(boundary+page/2,page/2,0)==Status::Ok);
    swap(page-1,Status::ShortCopy);
    check(boundary-page,page,0);
    check(boundary,page/2,0x45);
    swap(SIZE_MAX,Status::Ok);
    check(boundary-page,page/2,0);
    check(boundary-page/2,page/2,0x59);
    check(boundary,page,0);
    assert(f.disk.snapshot().usedBytes==bootWriteLimit);
    assert(f.disk.recycling().splitZero==before.splitZero+3);
    assert(f.disk.recycling().zeroPages==before.zeroPages+3);
    puts("R60 1 GiB: adjacent, reverse, duplicate, overlapping and cross-page trim, half-zero writes, atomic partial swap");
}
void slabTest(Fixture &f,Buffer &b) {
    Extent all{0,logical/sector};
    auto trim=[&](size_t start,size_t bytes) {
        Extent e{start/sector,bytes/sector};
        assert(f.disk.discard(f.gate,true,&e,1)==Status::Ok);
    };
    auto write=[&](size_t start,size_t bytes,uint8_t value){
        memset(b.b.data(),value,bytes);
        assert(f.io(b,true,start,bytes)==Status::Ok);
    };
    auto readByteRange=[&](size_t start,size_t bytes,uint8_t value){
        assert(f.io(b,false,start,bytes)==Status::Ok);
        for(size_t i=0;i<bytes;++i)assert(b.b[i]==value);
    };
    auto consistent=[&](){
        auto s=f.disk.snapshot();auto r=f.disk.recycling();
        assert(s.usedBytes+r.freePages*page<=s.poolBytes);
        assert(!r.pendingBytes&&s.poolBytes==r.pinnedBytes+Heap::live*group);
        assert(r.idleBytes<=Heap::live*group);
    };
    auto before=f.disk.recycling();
    auto pinned=before.pinnedBytes;
    assert(pinned==258560*1024&&f.disk.snapshot().poolBytes==bootWriteLimit);
    assert(f.disk.discard(f.gate,true,&all,1)==Status::Ok);
    auto after=f.disk.recycling();
    assert(!Heap::live&&!f.disk.snapshot().usedBytes&&after.freePages==pinned/page);
    assert(after.returnedBytes-before.returnedBytes==bootWriteLimit-pinned);
    assert(!after.idleBytes);
    consistent();
    printf("R60 1 GiB: full UNMAP returned %zu KiB, pinned %zu KiB, remaining dynamic %u\n",
           size_t(after.returnedBytes-before.returnedBytes)/1024,size_t(pinned)/1024,Heap::live);
    for(auto i:bad) readByteRange(i*page,page,0);
    write(0,sector,0x71);
    readByteRange(sector,page-sector,0);
    assert(!Heap::live);
    // Prime only pinned storage. No allocator calls may occur under the
    // disk gate, even for failed preflight or when another I/O wins a race.
    for(size_t pos=0;pos<pinned;pos+=MiB) write(pos,std::min<size_t>(MiB,pinned-pos),0x13);
    assert(!Heap::live&&f.disk.snapshot().usedBytes==pinned);
    Heap::failAfter=0;
    write(pinned,page,0); // No backing required despite speculative OOM.
    memset(b.b.data(),1,page);
    assert(f.io(b,true,pinned,page)==Status::NoMemory);
    Heap::failAfter=~0u;
    // The first writer is paused outside the gate while the second fills
    // the same hole. The first must recheck and return its surplus allocation.
    Heap::pause=1;
    std::thread first([&](){
        Buffer local(sector);memset(local.b.data(),0x24,sector);
        assert(f.io(local,true,pinned,sector,nullptr,false)==Status::Ok);
    });
    Heap::waitFor(3);
    write(pinned+sector,sector,0x42);
    Heap::pause=0;first.join();
    readByteRange(pinned,sector,0x24);
    readByteRange(pinned+sector,sector,0x42);
    readByteRange(pinned+2*sector,page-2*sector,0);
    assert(Heap::live==1);
    for(size_t i=0;i<16;++i) write(pinned+i*MiB,MiB,0x31);
    consistent();
    assert(Heap::live==16*MiB/group);
    // Partially mapped groups must survive neighboring releases. A six MiB
    // trim releases four MiB and leaves two MiB ready for a near-term reuse.
    trim(pinned+4*MiB-page*3,page*3);
    auto returned=f.disk.recycling().returnedBytes;
    trim(pinned+4*MiB,6*MiB);
    assert(f.disk.recycling().returnedBytes==returned+4*MiB);
    assert(f.disk.recycling().idleBytes==2*MiB);
    readByteRange(pinned+4*MiB-group,page,0x31);
    readByteRange(pinned+4*MiB-page*3,page*3,0);
    readByteRange(pinned+10*MiB,page,0x31);
    auto live=Heap::live;
    for(size_t i=0;i<16;++i) {
        write(pinned+4*MiB,MiB,0x63);
        trim(pinned+4*MiB,MiB);
        assert(Heap::live==live&&f.disk.recycling().returnedBytes==returned+4*MiB);
    }
    consistent();
    // Fully detached storage is inaccessible while IOFreeData is blocked.
    // A concurrent partial rewrite must survive completion of the old trim.
    Heap::pause=2;
    std::thread releasing([&](){ trim(0,logical); });
    Heap::waitFor(3);
    auto r=f.disk.recycling();auto current=f.disk.snapshot();
    assert(r.pendingBytes>0&&r.pendingBytes<=65*group);
    assert(current.poolBytes+r.pendingBytes==pinned+Heap::live*group);
    readByteRange(pinned,page,0);
    write(pinned,sector,0x59);
    Heap::pause=0;releasing.join();
    consistent();
    readByteRange(pinned,sector,0x59);
    readByteRange(pinned+sector,page-sector,0);
    assert(!Heap::live);
    // Simultaneous growth, release and descriptor writes above the pinned
    // region, with overlapping global free lists and disjoint client data.
    for(size_t pos=0;pos<pinned;pos+=MiB) write(pos,std::min<size_t>(MiB,pinned-pos),0x34);
    std::vector<std::thread> workers;
    for(size_t t=0;t<6;++t) workers.emplace_back([&,t](){
        Buffer local;
        const auto at=pinned+(2*t+1)*MiB;
        for(unsigned n=0;n<32;++n) {
            uint8_t val=uint8_t(1+32*t+n);
            memset(local.b.data(),val,MiB);
            assert(f.io(local,true,at,MiB,nullptr,false)==Status::Ok);
            assert(f.io(local,false,at,MiB,nullptr,false)==Status::Ok);
            for(auto v:local.b)assert(v==val);
            trim(at,MiB);
        }
    });
    for(auto &w:workers)w.join();
    consistent();
    assert(f.disk.snapshot().usedBytes==pinned+page);
    // Leave a partially populated slab, then repeat teardown and reopening.
    write(pinned+2*MiB,page,0x6b);assert(Heap::live);
    f.disk.close();f.disk.close();
    assert(!Heap::live&&!f.disk.snapshot().poolBytes&&!f.disk.recycling().returnedBytes);
    assert(f.disk.open(f.in,{digest,nullptr},bootWriteLimit,true)==Status::Ok);
    assert(f.disk.snapshot().usedBytes==nonzero*page);
    consistent();
    puts("R60 slabs: unlocked allocation/free, bounded hysteresis, concurrent take/drop, 6 writers x 32 MiB, repeated close and reopen");
}
#endif
void capacityTest(const std::vector<uint8_t>&seed) {
    Fixture f(seed); Buffer b;
    for(size_t i=0;i<1024;++i){
        memset(b.b.data(),int(i%251+1),MiB);
#ifndef PLR_R59_BASELINE
        if(i==252) {
            auto before=f.disk.snapshot();Heap::failAfter=Heap::live+2;
            const auto old=Heap::live;
            assert(f.io(b,true,i*MiB,MiB)==Status::NoMemory);
            assert(f.disk.snapshot().usedBytes==before.usedBytes && Heap::live==old);
            Heap::failAfter=~0u;
        }
#endif
        assert(f.io(b,true,i*MiB,MiB)==Status::Ok);
    }
    assert(f.disk.snapshot().usedBytes==bootWriteLimit);
    memset(b.b.data(),0x59,MiB);
    assert(f.io(b,true,bootWriteLimit,MiB)==Status::NoSpace);
    assert(f.io(b,false,bootWriteLimit,MiB)==Status::Ok);
    for(auto c:b.b)assert(!c);
#ifdef PLR_R59_BASELINE
    assert(f.io(b,true,bootWriteLimit,MiB)==Status::NoSpace);
    puts("R59 host-only: full at 1024 MiB, even zero-only growth refused");
#else
    auto refusal=f.disk.refusal(0);
    assert(refusal.cause==3 && refusal.write && refusal.block==bootWriteLimit/sector);
    assert(refusal.usedKiB==bootWriteLimit/1024 && !refusal.freePages);
    assert(f.io(b,true,bootWriteLimit,MiB)==Status::Ok);
    // At cap, release and provision a different page in the same request.
    memset(b.b.data(),0,2*page);memset(b.b.data()+page,0x42,page);
    assert(f.io(b,true,bootWriteLimit-page,2*page)==Status::Ok);
    assert(f.disk.snapshot().usedBytes==bootWriteLimit && f.disk.recycling().zeroPages==1);
    assert(f.io(b,false,bootWriteLimit-page,2*page)==Status::Ok);
    for(size_t i=0;i<2*page;++i)assert(b.b[i]==(i>=page?0x42:0));
    // Across the cap: retain one neighbor, churn the other 1023 MiB.
    const auto heap=Heap::live;
    for(size_t i=0;i<1023;++i){
        Extent e{i*MiB/sector,MiB/sector};
        assert(f.disk.discard(f.gate,true,&e,1)==Status::Ok);
        memset(b.b.data(),int((i+7)%251+1),MiB);
        assert(f.io(b,true,logical-(i+1)*MiB,MiB)==Status::Ok);
        assert(f.io(b,false,i*MiB,MiB)==Status::Ok);
        for(auto c:b.b)assert(!c);
    }
    assert(Heap::live==heap && f.disk.snapshot().usedBytes==bootWriteLimit);
    assert(f.disk.snapshot().spaceRefusals==1 && f.disk.snapshot().allocRefusals==1);
    for(size_t i=0;i<1023;++i) {
        assert(f.io(b,false,logical-(i+1)*MiB,MiB)==Status::Ok);
        for(auto c:b.b)assert(c==(i+7)%251+1);
    }
    assert(f.io(b,false,1023*MiB,MiB)==Status::Ok);
    for(size_t i=0;i<MiB-page;++i)assert(b.b[i]==1023%251+1);
    puts("R60 host-only: 1024 MiB cap; OOM rollback; zero-page swap; 1023 MiB trim and verified reuse without growth");
    splitAtCap(f,b);
    slabTest(f,b);
#endif
}
#ifndef PLR_R59_BASELINE
void model(const std::vector<uint8_t>&seed) {
    Fixture f(seed);
    constexpr size_t size=3*MiB,at=logical-size;
    Buffer buf(MiB);
    std::vector<uint8_t> truth(size);
    std::mt19937 rng(60);
    for(unsigned j=0;j<4000;++j){
        const size_t length=(1+rng()%(j%10?81:2048))*sector;
        size_t pos=rng()%((size-length)/sector+1)*sector;
        if(j==0)pos=sector;
        switch(rng()%5) {
        case 0:{
            Extent e{(at+pos)/sector,length/sector};
            assert(f.disk.discard(f.gate,true,&e,1)==Status::Ok);
            memset(truth.data()+pos,0,length);
            break;
        }
        case 1:case 2:case 3:{
            memset(buf.b.data(),j%4?int(rng()%255+1):0,length);
            const bool fault=j%11==0;
            buf.cutoff=fault ? rng()%length : SIZE_MAX;
            size_t ack=SIZE_MAX;
            assert(f.io(buf,true,at+pos,length,&ack)==(fault?Status::ShortCopy:Status::Ok));
            assert(ack==(fault?0:length));
            if(!fault)memcpy(truth.data()+pos,buf.b.data(),length);
            buf.cutoff=SIZE_MAX;
            break;
        }
        default: break;
        }
        assert(f.io(buf,false,at+pos,length)==Status::Ok);
        assert(!memcmp(buf.b.data(),truth.data()+pos,length));
        assert(f.disk.snapshot().usedBytes+f.disk.recycling().freePages*page<=f.disk.snapshot().poolBytes);
    }
    Buffer all(size);assert(f.io(all,false,at,size)==Status::Ok);
    assert(all.b==truth);
    std::vector<std::thread> threads;
    for(size_t t=0;t<4;++t)threads.emplace_back([&f,t](){
        Buffer b(page);
        const size_t off=logical-(t+1)*page;
        Extent e{off/sector,page/sector};
        for (unsigned i=0;i<2000;++i){
            memset(b.b.data(),int(i%255+1),page);
            assert(f.io(b,true,off,page,nullptr,false)==Status::Ok);
            assert(f.io(b,false,off,page,nullptr,false)==Status::Ok);
            for(auto c:b.b)assert(c==i%255+1);
            assert(f.disk.discard(f.gate,true,&e,1)==Status::Ok);
        }
    });
    for(auto &th:threads)th.join();
    puts("R60 host-only: 4000 randomized block operations against byte model; four concurrent writers, 8000 trim cycles");
}
#endif
}
int main(int argc,char **argv){
    assert(argc==2 || (argc==3 && !strcmp(argv[2],"--capacity")));
    std::vector<uint8_t> seed(packedBytes);
    auto *fp=fopen(argv[1],"rb"); assert(fp);
    assert(fread(seed.data(),1,seed.size(),fp)==seed.size() && fgetc(fp)==EOF);
    fclose(fp);
    replay(seed);
#ifndef PLR_R59_BASELINE
    model(seed);
#endif
    if(argc==3)capacityTest(seed);
}
