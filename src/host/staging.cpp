// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrReceive.hpp"
#include "PlrVolatileCore.hpp"
#include <cstdlib>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <algorithm>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
using namespace plrstage;
extern "C" const vr_crypto *plr_test_crypto(void);
static int ro(const char *name,size_t n){
    int fd=open(name,O_RDONLY|O_NOFOLLOW);
    struct stat st{};
    assert(fd>=0 && !fstat(fd,&st) && S_ISREG(st.st_mode) && (uint64_t)st.st_size==n);
    return fd;
}
static void readExact(int fd,void *p,size_t n,uint64_t at){
    auto ptr=(uint8_t*)p;
    while(n){ssize_t done=pread(fd,ptr,n,at);assert(done>0);n-=done;ptr+=done;at+=done;}
}
static Span allocate(size_t n){
    auto bytes=rounded(n);
    auto p=(uint8_t*)mmap(nullptr,bytes+align,PROT_READ|PROT_WRITE,MAP_ANON|MAP_PRIVATE,-1,0);
    assert(p!=MAP_FAILED);
    uintptr_t at=rounded((uintptr_t)p);
    size_t skip=at-(uintptr_t)p;
    if(skip)assert(!munmap(p,skip));
    assert(!munmap(p+skip+bytes,align-skip));
    return {(uint8_t*)at,bytes};
}
struct File {int fd;uint64_t at;};
struct Probe {int fd;uint64_t at;uint8_t data[PLR_FRAME];};
size_t compare(void *ctx,uint64_t off,const uint8_t *p,size_t n){
    auto v=(Probe*)ctx;
    assert(n && n<=sizeof(v->data));readExact(v->fd,v->data,n,v->at+off);
    assert(!memcmp(v->data,p,n));return n;
}
struct Slab {
    static inline unsigned live=0;
    static uint8_t *take(){live++;return (uint8_t*)std::malloc(plrdata::group);}
    static void drop(uint8_t *p){assert(live);live--;std::free(p);}
};
struct Page {
    uint8_t data[4096];
    uint64_t readBytes(uint64_t at,void *p,uint64_t n){assert(at+n<=4096);memcpy(p,data+at,n);return n;}
    uint64_t writeBytes(uint64_t at,const void *p,uint64_t n){assert(at+n<=4096);memcpy(data+at,p,n);return n;}
};
static void exercise_data(const Storage &s,const vr_crypto &crypto){
    plr_volatile_input in={};
    in.seed=s.seed.p;in.seedBytes=s.seed.n;
    in.limit=PlrDataLimit::Sparse256MiB;in.pool=PlrDataPool::Lazy16KiB;
    auto table=allocate(plrdata::tableBytes(in.limit,in.pool));in.table={table.p,table.capacity};
    plrdata::Disk<Slab> disk;
    using Result=plrdata::Status;
    std::mutex lock;
    bool online=true;Page page={},orig={};
    const uint64_t at=211125;
    auto io=[&](bool output) {
        unsigned hits=0;
        auto check=[&](Result ok,uint64_t actual){assert(ok==Result::Ok && actual==4096);hits++;};
        assert(disk.submit(lock,online,page,!output,output,at,8,4096,check)==Result::Ok && hits==1);
    };
    assert(disk.open(in,crypto)==Result::Ok);
    assert(disk.matches(plrdata::expectedUUID) && !disk.matches(plr_OS.uuid) && !disk.matches(plr_SystemOS.uuid));
    io(false);orig=page;
    for(size_t i=0;i<4096;i++)page.data[i]^=0x5a;
    Page changed=page;
    io(true);page={};io(false);assert(!memcmp(page.data,changed.data,4096));
    disk.close();assert(!Slab::live);
    assert(disk.open(in,crypto)==Result::Ok);
    io(false);assert(!memcmp(page.data,orig.data,4096));
    disk.close();assert(!Slab::live);assert(!munmap(table.p,table.capacity));
}
#ifdef PLR_TEST_GROUP
#include "group-transfer.hpp"
#endif
int main(int argc,char **argv){
    assert(argc==8);
    File files[maxSlots]={};
    unsigned k=0;
    files[k++]={ro(argv[1],plrdata::packedBytes),0};
    const plr_plan *plans[]={&plr_SystemOS,&plr_OS};
    for(unsigned j=0;j<2;j++){
        auto &p=*plans[j];
        uint64_t n=0;
        for(unsigned i=0;i<p.pieces;i++)n+=p.data[i].n;
        int fd=ro(argv[2+2*j],n+p.index.n);
        files[k++]={fd,n};files[k++]={ro(argv[3+2*j],p.proof.n),0};
        uint64_t pos=0;
        for(unsigned i=0;i<p.pieces;i++){files[k++]={fd,pos};pos+=p.data[i].n;}
    }
    auto &crypto=*plr_test_crypto();
    assert(k==slots());
    Span spans[maxSlots]={};uint64_t sum=0,committed=0;
    for(unsigned i=0;i<k;i++){
        spans[i]=allocate(expected(i).bytes);sum+=expected(i).bytes;
        committed+=spans[i].capacity;
    }
    Span buffer=allocate(block);
    readExact(files[0].fd,buffer.p,expected(0).bytes,0);
    Storage s={};Receiver rx;
    unsigned rejects=0;
    for(unsigned test=0;test<12;test++){
        Receiver r;
        if(test==0){assert(!r.init(spans,k-1,crypto));}
        else if(test==1){
            auto p=spans[1].p;spans[1].p=spans[0].p;
            assert(!r.init(spans,k,crypto));spans[1].p=p;
        }else if(test==2){++spans[0].p;assert(!r.init(spans,k,crypto));--spans[0].p;}
        else if(test==3){spans[0].capacity--;assert(!r.init(spans,k,crypto));spans[0].capacity++;}
        else{
            assert(r.init(spans,k,crypto));
            if(test==4)assert(!r.consume(1,0,buffer.p,32));
            if(test==5)assert(!r.consume(0,4,buffer.p,32));
            if(test==6)assert(!r.consume(0,0,buffer.p,0));
            if(test==7)assert(!r.consume(0,0,buffer.p,expected(0).bytes+1));
            if(test==8)assert(!r.consume(0,0,spans[0].p,1));
            if(test==9){
                buffer.p[20]^=1;
                assert(!r.consume(0,0,buffer.p,expected(0).bytes));
                buffer.p[20]^=1;
            }
            if(test==10){assert(r.consume(0,0,buffer.p,32));assert(!r.consume(0,0,buffer.p,32));}
            if(test==11){assert(r.consume(0,0,buffer.p,32));assert(!r.finish(s));}
        }
        assert(!r.finish(s) && !s.seed.p);rejects++;
    }
    assert(rx.init(spans,k,crypto));
    unsigned units=0;
    for(unsigned i=0;i<k;i++){
        auto n=expected(i).bytes;
        for(uint32_t pos=0;pos<n;){
            size_t len=std::min(n-pos,block);readExact(files[i].fd,buffer.p,len,files[i].at+pos);
            assert(rx.consume(i,pos,buffer.p,len));pos+=len;++units;
        }
        // After each hash check, pin the page protection in the host model.
#ifndef PLR_TEST_FIRMWARE
        assert(!mprotect(spans[i].p,spans[i].capacity,PROT_READ));
#endif
    }
    assert(rx.received()==sum && rx.finish(s));
    assert(!rx.finish(s));rejects++;
    assert(!munmap(buffer.p,buffer.capacity));
#ifdef PLR_TEST_GROUP
#ifdef PLR_TEST_FIRMWARE
    plrgroup::regroup(spans,s,crypto,files);
#else
    plrgroup::regroup(spans,s,crypto);
#endif
#endif
    plr_disk disks[2]={};Span scratch[2]={};Probe ref[2]={};
    for(unsigned i=0;i<2;i++){
        auto p=plans[i];scratch[i]=allocate(plr_workspace(p));
        assert(plr_open(&disks[i],p,i?&s.os:&s.system,scratch[i].p,scratch[i].capacity,&crypto)==PLR_OK);
        ref[i].fd=ro(argv[6+i],p->bytes);
    }
    exercise_data(s,crypto);
    for(unsigned j=0;j<2048;j++){
        unsigned i=j%2;auto &d=disks[i];uint64_t blocks=d.plan->bytes/512,done=0;
        uint64_t at=j<2?0:j<4?blocks-8:(uint64_t(j)*2147483647ULL)%(blocks-8);
        ref[i].at=at*512;
        assert(plr_io(&d,0,at,8,compare,&ref[i],&done)==PLR_OK && done==4096);
        assert(plr_io(&d,1,at,8,compare,&ref[i],&done)==PLR_READONLY && done==0);
    }
    for(auto &w:scratch)assert(!munmap(w.p,w.capacity));
    for(unsigned i=0;i<k;i++)assert(!munmap(spans[i].p,spans[i].capacity));
    printf("{\"scope\":\"Intel Mac RAM, no USB or firmware\",\"received\":%llu,\"padded\":%llu,\"slots\":%u,\"chunk_max\":%zu,\"messages\":%u,\"rejects\":%u,\"read_only_mappings\":true,\"mixed_reads\":2048,\"writes_rejected\":2048,\"data_reimport_exact_test_page\":true}\n", rx.received(),committed,k,block,units,rejects);
}
