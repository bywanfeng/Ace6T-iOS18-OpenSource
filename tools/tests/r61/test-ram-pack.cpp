// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "RamFixture.inc"

static uint8_t pattern(size_t i){return uint8_t(i%251+1);}
#if !PRIOR
// Allocate in group order but scatter the logical page numbers. A single
// list of partially filled groups can strand dense destinations behind a
// newly emptied slot. Bound the work in slices, never in wall-clock time.
static void scattered(const std::vector<uint8_t> &seed,unsigned keep,bool random) {
    Fixture f(seed);
    auto &d=f.disk;
    Extent all{0,logical/sector};
    assert(d.discard(f.gate,true,&all,1)==Status::Ok);
    const size_t pinned=d.recycling().pinnedBytes;
    constexpr unsigned groups=4096;
    constexpr size_t base=logical-groups*group;
    assert(base>pinned);
    Buffer b;
    memset(b.b.data(),0x6f,MiB);
    for (size_t off=0;off<pinned;off+=MiB)
        assert(f.io(b,true,off,std::min(MiB,pinned-off))==Status::Ok);
    std::vector<unsigned> order(4*groups);
    for (unsigned i=0;i<order.size();++i) order[i]=(i%4)*groups+i/4;
    if (random) std::shuffle(order.begin(),order.end(),std::mt19937(20));
    auto addr=[&](unsigned i) { return base+order[i]*page; };
    auto live=[&](unsigned i) { return i%4<(keep ? keep : (1+(i/4)%3)); };
    std::vector<Extent> holes;
    for (unsigned i=0;i<order.size();++i) {
        const uint32_t tag=i+1;
        for (size_t k=0;k<page;k+=sizeof tag) memcpy(b.b.data()+k,&tag,sizeof tag);
        assert(f.io(b,true,addr(i),page)==Status::Ok);
        if (!live(i)) holes.push_back({addr(i)/sector,page/sector});
    }
    assert(d.discard(f.gate,true,holes.data(),uint32_t(holes.size()))==Status::Ok);
    auto start=d.snapshot();
    assert(start.poolBytes==pinned+groups*group && start.usedBytes==start.poolBytes-holes.size()*page);
    unsigned passes=0;
    while (d.snapshot().poolBytes>=start.usedBytes+4*MiB) {
        assert(++passes<=8);
        PackStats pass{};
        for (unsigned k=0;k<1024 && d.packStep(f.gate,true,pass);++k) {}
        assert(pass.scanned<=logical/page && pass.moved<=4096 && pass.dropped<=4096);
        assert(!pass.busy && (pass.moved || pass.dropped));
    }
    for (unsigned i=0;i<order.size();++i) {
        assert(f.io(b,false,addr(i),page)==Status::Ok);
        for (size_t k=0;k<page;k+=sizeof(uint32_t)) {
            uint32_t tag;
            memcpy(&tag,b.b.data()+k,sizeof tag);
            assert(tag==(live(i) ? i+1 : 0u));
        }
    }
    auto finish=d.snapshot();
    assert(start.usedBytes==finish.usedBytes && finish.poolBytes==pinned+Heap::live*group);
    assert(d.recycling().freePages*page+finish.usedBytes==finish.poolBytes);
    printf("scattered groups=%u keep=%u random=%d passes=%u\n",groups,keep,int(random),passes);
}

static void runMaintenance(Fixture &f,size_t base,size_t total,unsigned keep) {
    auto &d=f.disk;
    const auto s=d.snapshot();
    const auto before=d.recycling();
    PackStats off{};
    assert(!d.packStep(f.gate,false,off) && !off.busy && !off.scanned);
    f.gate.lock();
    std::thread blocked([&] {
        PackStats busy{};
        assert(!d.packStep(f.gate,true,busy) && busy.busy==1 && !busy.scanned);
    });
    blocked.join();
    f.gate.unlock();
    // Exercise lock-free disposal. During a paused release the old slot
    // must be inaccessible, but neighboring pages must still be coherent.
    Heap::pause=2;
    std::thread retire([&] {
        PackStats r{};
        while (!r.dropped) assert(d.packStep(f.gate,true,r) || r.dropped);
    });
    Heap::waitFor(3);
    f.gate.lock();
    auto pending=d.recycling();
    assert(pending.pendingBytes && pending.pendingBytes<=4*group);
    assert(d.snapshot().poolBytes+pending.pendingBytes==s.poolBytes);
    f.gate.unlock();
    Buffer b(page);
    assert(f.io(b,false,base,page)==Status::Ok);
    for(auto x:b.b) assert(x==pattern(0));
    memset(b.b.data(),0x57,sector);
    assert(f.io(b,true,base+keep*page,sector)==Status::Ok);
    assert(f.io(b,false,base+keep*page,page)==Status::Ok);
    for(size_t k=0;k<page;++k) assert(b.b[k]==(k<sector?0x57:0));
    Extent e{(base+keep*page)/sector,1};
    assert(d.discard(f.gate,true,&e,1)==Status::Ok);
    Heap::pause=0;
    retire.join();
    assert(!d.recycling().pendingBytes);
    // Concurrent read/write traffic uses other live pages, including
    // partially populated dynamic groups. No timer may block on the gate.
    std::atomic<bool> start=false;
    std::thread io([&] {
        Buffer buf(page);
        std::mt19937 rng(128+keep);
        start=true;
        for (unsigned n=0;n<8192;++n) {
            const size_t i=(rng()%(total/group))*4+rng()%keep;
            memset(buf.b.data(),pattern(i),page);
            assert(f.io(buf,true,base+i*page,page,nullptr,false)==Status::Ok);
            assert(f.io(buf,false,base+i*page,page,nullptr,false)==Status::Ok);
            for (auto x:buf.b) assert(x==pattern(i));
        }
    });
    while (!start) std::this_thread::yield();
    for (unsigned n=0;n<128;++n) {
        PackStats pass{};
        for (unsigned k=0;k<1024 && d.packStep(f.gate,true,pass);++k) {}
        assert(pass.scanned<=logical/page && pass.moved<=4096 && pass.dropped<=4096);
    }
    io.join();
    const size_t target=std::max<size_t>(s.usedBytes,before.pinnedBytes);
    unsigned ticks=0;
    while (d.snapshot().poolBytes>=target+4*MiB) {
        assert(++ticks<=512);
        PackStats pass{};
        for (unsigned k=0;k<1024;++k) {
            auto old=pass;
            bool more=d.packStep(f.gate,true,pass);
            assert(pass.scanned-old.scanned<=1024 && pass.moved-old.moved<=4 &&
                   pass.dropped-old.dropped<=4 && !pass.busy);
            if (!more) break;
        }
        assert(pass.scanned<=logical/page && pass.moved<=4096 && pass.dropped<=4096);
    }
    auto after=d.snapshot();
    auto r=d.recycling();
    assert(after.usedBytes==s.usedBytes && after.poolBytes>=target && !r.pendingBytes);
    assert(after.poolBytes==before.pinnedBytes+Heap::live*group);
    assert(r.returnedBytes-before.returnedBytes==s.poolBytes-after.poolBytes);
    assert(r.freePages*page+after.usedBytes==after.poolBytes && !r.idleBytes);
    assert(r.pagesTrimmed==before.pagesTrimmed+1 && !after.shortCopies &&
           !after.spaceRefusals && !after.allocRefusals);
    printf("after pool=%lluKiB dynamic=%zuKiB returned=%lluKiB\n",
           after.poolBytes/1024,Heap::live*group/1024,(r.returnedBytes-before.returnedBytes)/1024);
}
#endif
static void exercise(Fixture &f, unsigned keep, size_t total) {
    Buffer b;
    Extent all{0,logical/sector};
    const size_t pinned=f.disk.recycling().pinnedBytes;
    assert(f.disk.discard(f.gate,true,&all,1)==Status::Ok);
    assert(!Heap::live && f.disk.snapshot().poolBytes==pinned);
    const size_t base=logical-total;
    assert(!(base%group) && total>=pinned);
    for(size_t offset=0;offset<total;offset+=MiB) {
        size_t n=std::min(MiB,total-offset);
        for(size_t k=0;k<n;k+=page) memset(b.b.data()+k,pattern((offset+k)/page),page);
        assert(f.io(b,true,base+offset,n)==Status::Ok);
    }
    assert(f.disk.snapshot().poolBytes==total);
    std::vector<Extent> holes;
    for(size_t offset=0;offset<total;offset+=group)
        holes.push_back({(base+offset+keep*page)/sector,(4-keep)*page/sector});
    assert(f.disk.discard(f.gate,true,holes.data(),uint32_t(holes.size()))==Status::Ok);
    auto before=f.disk.snapshot();
    assert(before.usedBytes==total/4*keep && before.poolBytes==total);
    assert(!f.disk.recycling().idleBytes && Heap::live*group==total-pinned);
    printf("keep=%u/4 resident=%lluKiB pool=%lluKiB live_dynamic=%zuKiB empty_groups=0\n",
           keep,before.usedBytes/1024,before.poolBytes/1024,Heap::live*group/1024);
#if !PRIOR
    runMaintenance(f,base,total,keep);
#endif
    for(size_t offset=0;offset<total;offset+=MiB) {
        size_t n=std::min(MiB,total-offset);
        assert(f.io(b,false,base+offset,n)==Status::Ok);
        for(size_t k=0;k<n;k+=page) {
            const size_t i=(offset+k)/page;
            const uint8_t val=i%4<keep?pattern(i):0;
            for(size_t j=k;j<k+page;++j) assert(b.b[j]==val);
        }
    }
    assert(f.disk.discard(f.gate,true,&all,1)==Status::Ok);
    assert(!Heap::live && f.disk.snapshot().poolBytes==pinned);
}
int main(int argc,char **argv) {
    assert(argc==3);
    std::vector<uint8_t> seed(packedBytes);
    auto *fp=fopen(argv[1],"rb");assert(fp);
    assert(fread(seed.data(),1,seed.size(),fp)==seed.size() && fgetc(fp)==EOF);
    fclose(fp);
#if !PRIOR
    for (unsigned k:{0u,2u,3u}) for (bool random:{false,true}) scattered(seed,k,random);
#endif
    Fixture f(seed);
    size_t size=atoi(argv[2])?bootWriteLimit:384*MiB;
    for(unsigned keep=1;keep<4;++keep) exercise(f,keep,size);
    puts("PASS fragmented Data, all bytes checked, no stale reads or outstanding allocations");
}
