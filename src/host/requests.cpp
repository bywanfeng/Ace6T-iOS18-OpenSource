// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrRequest.hpp"
#include <thread>
#include <mutex>
#include <atomic>
#include <cstdio>
#include <cassert>
#include <cstring>
using namespace plr;
struct Destination {
    const uint8_t *bytes;
    uint64_t length;
    unsigned mode;
};
static size_t deliver(void *ctx,uint64_t off,const uint8_t *p,size_t n) {
    auto *v=static_cast<Destination *>(ctx);
    assert(v && v->bytes && n && off<v->length && n<=v->length-off);
    assert(!std::memcmp(v->bytes+off,p,n));
    if(v->mode==1)return n/2;
    if(v->mode==2)return n+1;
    return n;
}
struct Gate {
    std::mutex mutex;
    static thread_local bool held;
    void lock(){assert(!held);mutex.lock();held=true;}
    void unlock(){assert(held);held=false;mutex.unlock();}
};
thread_local bool Gate::held=false;
extern "C" void test_requests(plr_disk *d,const uint8_t *raw,const char *name) {
    assert(d && d->plan && d->view.hashes);
    Gate gate;
    bool online=true;
    auto blocks=d->plan->bytes/512;
    auto forbidden=[](bool,uint64_t){ assert(false); };
    Destination out={raw,512,0};
    auto refuse=[&](bool input,bool output,uint64_t sec,uint64_t n,uint64_t len,Request why) {
        assert(submit(gate,online,*d,input,output,sec,n,len,deliver,&out,forbidden)==why);
        assert(!Gate::held);
    };
    assert(sameUUID(*d,d->plan->uuid));
    assert(!sameUUID(*d,nullptr));
    assert(!sameUUID(*d,d->plan==&plr_OS?plr_SystemOS.uuid:plr_OS.uuid));
    for(int i=0;i<16;i++) {
        uint8_t bad[16];std::memcpy(bad,d->plan->uuid,16);bad[i]^=1;assert(!sameUUID(*d,bad));
    }
    refuse(false,true,0,1,512,Request::ReadOnly);
    refuse(true,true,0,1,512,Request::ReadOnly);
    refuse(false,false,0,1,512,Request::BadArgument);
    refuse(true,false,0,1,511,Request::BadArgument);
    refuse(true,false,0,0,0,Request::BadArgument);
    refuse(true,false,blocks,1,512,Request::BadArgument);
    refuse(true,false,blocks-1,2,1024,Request::BadArgument);
    refuse(true,false,1,UINT64_MAX,512,Request::BadArgument);
    online=false;refuse(true,false,0,1,512,Request::Offline);online=true;
    unsigned calls=0;
    for(unsigned i=1;i<=2;i++) {
        out.mode=i;
        auto bad=[&](bool ok,uint64_t n){ assert(!Gate::held && !ok && n==(i==1?256u:0u));calls++; };
        assert(submit(gate,online,*d,true,false,0,1,512,deliver,&out,bad)==Request::Accepted);
    }
    out.mode=0;
    auto nested=[&](bool ok,uint64_t n){assert(!Gate::held && ok && n==512);calls++;};
    auto done=[&](bool ok,uint64_t n) {
        assert(!Gate::held && ok && n==512);calls++;
        assert(submit(gate,online,*d,true,false,0,1,512,deliver,&out,nested)==Request::Accepted);
    };
    assert(submit(gate,online,*d,true,false,0,1,512,deliver,&out,done)==Request::Accepted);
    assert(calls==4);
    uint64_t nil=123;
    d->busy=1;
    assert(plr_io(d,0,0,1,deliver,&out,&nil)==PLR_BUSY && nil==0);
    d->busy=0;
    // One frame spanning a 128 KiB boundary: corrupt its first page before any copy.
    d->frame[31*4096]^=1;
    auto error=[&](bool ok,uint64_t n){assert(!Gate::held && !ok && n==0);calls++;};
    assert(submit(gate,online,*d,true,false,255,2,1024,deliver,&out,error)==Request::Accepted);
    assert(calls==5);
    constexpr unsigned threads=6, iters=512;
    std::atomic<unsigned> count{0};
    std::thread workers[threads];
    for(unsigned t=0;t<threads;t++)workers[t]=std::thread([&,t](){
        uint64_t state=0x4667+t*0x691;
        for(unsigned k=0;k<iters;k++){
            state=state*6364136223846793005ULL+1;
            const auto n=1+((state>>40)%514),sec=state%(blocks-n+1);
            Destination dst={raw+sec*512,n*512,0};
            auto check=[&](bool ok,uint64_t bytes){
                assert(!Gate::held && ok && bytes==n*512);count++;
            };
            assert(submit(gate,online,*d,true,false,sec,n,n*512,deliver,&dst,check)==Request::Accepted);
        }
    });
    for(auto &t:workers)t.join();
    assert(count==threads*iters);
    // Stop waits for a read in progress and completion is allowed to re-enter after stop.
    std::atomic<bool> stop{false};
    gate.lock();
    std::thread late([&]{
        stop.store(true);
        refuse(true,false,0,1,512,Request::Offline);
    });
    while(!stop.load())std::this_thread::yield();
    online=false;
    gate.unlock();
    late.join();
    std::printf("{\"volume\":\"%s\",\"threads\":%u,\"concurrent_reads\":%u,\"reentrant\":true,\"partial_copy_checked\":true,\"offline_rejected\":true,\"uuid_negative_cases\":18,\"driver_runtime\":false}\n",name,threads,count.load());
}
