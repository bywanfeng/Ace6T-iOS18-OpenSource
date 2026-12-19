// SPDX-License-Identifier: BSD-2-Clause-Patent
// No IOKit emulation: exercise the same policy templates, with observations
// from a deterministic test fixture. No memory addresses are dereferenced.
#include <cassert>
#include <cstring>
#include <cstdio>
#include <thread>
#include <vector>
#include <algorithm>
#include <atomic>
#include "PlrOrder.hpp"
namespace plrgroup {
#include "Relative.inc"
unsigned invalidMaps=0, lifeCases=0, candidates=0, cursors=0;
Inventory inventory(){
    Inventory v{};
    v.mappingEpoch=v.reservationEpoch=123;
    v.xnu=modelWindow;
    v.mapped=v.reserved=slots()+2;
    assert(v.mapped==sizeof(model)/sizeof(*model) && v.mapped==40);
    for(unsigned i=0;i<v.mapped;i++){
        const bool ro=i<slots();
        v.regions[i]={model[i],v.reservationEpoch,ro?Use::Immutable:Use::Scratch,i};
        // Dummy virtual addresses: unique slots 512 MiB apart, in a host-only model.
        auto p=reinterpret_cast<uint8_t *>((1ULL<<38)+(uint64_t(i)<<29));
        v.maps[i]={model[i],p,ro?read:read|write,0,0,i};
    }
    return v;
}
void arrays(){
    const auto orig=inventory();
    Inputs out{};
    assert(derive(orig,out)==Error::OK);
    auto reversed=orig;
    std::reverse(reversed.regions,reversed.regions+reversed.reserved);
    assert(derive(reversed,out)==Error::OK);
    assert(out.data.seed==orig.maps[0].address && out.data.table.p==orig.maps[slots()].address);
    assert(out.data.pieces[0].p==orig.maps[slots()+1].address && out.data.count==1);
    auto bad=[&](auto change,Error required){
        auto v=orig;
        change(v);
        unsigned char before[sizeof(out)];
        memcpy(before,&out,sizeof(out));
        assert(derive(v,out)==required && !memcmp(before,&out,sizeof(out)));
        ++invalidMaps;
    };
    bad([](auto &v){v.reserved--;},Error::Count);
    bad([](auto &v){v.mapped++;},Error::Count);
    bad([](auto &v){v.mapped=v.reserved=UINT32_MAX;},Error::Count);
    bad([](auto &v){v.mappingEpoch--;},Error::Epoch);
    bad([](auto &v){v.mappingEpoch=v.reservationEpoch=0;},Error::Epoch);
    bad([](auto &v){v.xnu.at++;},Error::Window);
    bad([](auto &v){v.xnu.bytes=0;},Error::Window);
    bad([](auto &v){v.xnu.at=UINT64_MAX-(granule-1);},Error::Window);
    for(unsigned i=0;i<orig.mapped;i++){
        bad([&](auto &v){v.maps[i].slot++;},Error::Layout);
        bad([&](auto &v){v.maps[i].extent.bytes-=granule;},Error::Layout);
        bad([&](auto &v){v.maps[i].extent.at|=1;},Error::Layout);
        bad([&](auto &v){v.maps[i].extent.at=UINT64_MAX-(granule-1);},Error::Layout);
        bad([&](auto &v){v.maps[i].extent.at=v.xnu.at;},Error::Window);
        bad([&](auto &v){v.maps[i].address=nullptr;},Error::Layout);
        bad([&](auto &v){v.maps[i].address=(uint8_t*)(UINTPTR_MAX-(granule-1));},Error::Layout);
        bad([&](auto &v){v.maps[i].address=(uint8_t*)1;},Error::Layout);
        bad([&](auto &v){v.maps[i].address=(uint8_t*)((uintptr_t)&v&~(granule-1));},Error::Context);
        bad([&](auto &v){v.maps[i].address=(uint8_t*)((uintptr_t)&out&~(granule-1));},Error::Context);
        bad([&](auto &v){v.maps[i].access^=write;},Error::Access);
        bad([&](auto &v){v.maps[i].access|=4;},Error::Access);
        bad([&](auto &v){v.maps[i].aliases=1;},Error::Alias);
        bad([&](auto &v){v.maps[i].dmaMappings=1;},Error::Alias);
        bad([&](auto &v){v.regions[i].generation++;},Error::Owner);
        bad([&](auto &v){v.regions[i].slot=v.mapped;},Error::Owner);
        bad([&](auto &v){v.regions[i].use=Use::Unavailable;},Error::Owner);
        bad([&](auto &v){v.regions[i].extent.bytes+=granule;},Error::Owner);
        bad([&](auto &v){v.regions[i].extent.at+=granule;},Error::Owner);
        bad([&](auto &v){v.regions[i]=v.regions[(i+1)%v.reserved];},Error::Owner);
        for(unsigned j=0;j<i;j++){
            bad([&](auto &v){v.maps[i].address=v.maps[j].address;},Error::Alias);
            bad([&](auto &v){v.maps[i].extent.at=v.regions[i].extent.at=v.maps[j].extent.at;},Error::Alias);
        }
    }
}
struct Parents {
    unsigned length,at=0,hit;
    bool valid=true,breakOnHit=false;
    int correct,other;
    bool isValid(){return valid;}
    int *getNextObject(){
        if(at==length)return nullptr;
        if(at++!=hit)return &other;
        if(breakOnHit)valid=false;
        return &correct;
    }
};
struct Cursor {
    unsigned count,index=0;
    bool good=true,ancestor=true;
    unsigned breakAt=3;
    int id=0;
    int *next(){
        bool present=index<count;
        if(++index==breakAt)good=false;
        return present?&id:nullptr;
    }
    bool valid(){return good;}
    bool under(int *i,int *w){return i==&id && w && ancestor;}
};
void matching(){
    const char *ids[]={"3AD4A2B9-F93B-466B-BDF1-F8E2A146872B","FDB3455B-C83F-40BC-9457-EA84D76983CC",
                       "44DDDD88-A5A0-4A4C-B409-ACF1D84D80EB"};
    for(unsigned i=0;i<Total;i++){
        char text[37];format(identity(i),text);assert(!strcmp(text,ids[i]));
        for(bool known:{false,true})for(bool wr:{false,true})
            assert(permission(i,known,wr)==(known && (wr==(i==Data))));
    }
    assert(!permission(Total,true,false) && !identity(Total));
    for(unsigned n=0;n<4;n++)for(unsigned b=1;b<=3;b++)for(bool under:{true,false}){
        Cursor c{n,0,true,under,b,0};
        int window=0;
        auto want=!n && b!=1?Match::Absent:n==1 && under && b==3?Match::Unique:Match::Ambiguous;
        assert(unique(c,&window)==want);
        ++cursors;
    }
    for(unsigned i=0;i<=257;i++)for(bool valid:{true,false})for(bool flip:{false,true}){
        Parents p{258,0,i,valid,flip,0,0};
        assert(ufsMediaHasAncestor(p,&p.correct)==(valid && !flip && i<256));
        ++candidates;
    }
}
enum class Fault { None, Prepare, Attach, Validate, Schedule, Begin, Current, Timeout, Duplicate,
                   LostBefore, LostDuring, LostAfter, Late };
struct Fixture {
    Fault fault;
    unsigned id;
    bool attached[3]{},running[3]{},registered[3]{},discarded[3]{};
    unsigned launched=0, delays=0, stopped=0, checking=Total, lost=System;
    unsigned order[3]={};
    bool fail(Fault f,unsigned i)const{return f==fault && id==i;}
    bool prepare(unsigned i){
        if(fail(Fault::Prepare,i))return false;
        attached[i]=true;
        return !fail(Fault::Attach,i);
    }
    bool validate(){return fault!=Fault::Validate;}
    bool schedule(){return fault!=Fault::Schedule;}
    void discard(unsigned i){
        assert(!running[i] && !registered[i] && !discarded[i]);
        attached[i]=false;discarded[i]=true;
    }
    bool begin(unsigned i){
        assert(attached[i] && !running[i]);
        if(fail(Fault::Begin,i))return false;
        running[i]=true;return true;
    }
    bool current(unsigned i){return !fail(Fault::Current,i);}
    void cancel(unsigned i){assert(running[i] && !registered[i]);running[i]=false;++stopped;}
    void announce(unsigned i){
        assert(!registered[i] && running[i] && launched<3);
        order[launched++]=i;registered[i]=true;
    }
    Match lookup(unsigned i){
        assert(registered[i]);
        if(checking==id && i==lost && i!=id && (
           (fault==Fault::LostBefore && !running[id]) ||
           (fault==Fault::LostDuring && running[id] && !registered[id]) ||
           (fault==Fault::LostAfter && registered[id])))return Match::Absent;
        if(fail(Fault::Duplicate,i))return Match::Ambiguous;
        if(fail(Fault::Timeout,i) || (fail(Fault::Late,i) && delays<300))return Match::Absent;
        return Match::Unique;
    }
    bool start(unsigned i){checking=i;return activate(*this,i);}
    bool wait(unsigned i){return confirm(*this,i);}
    void delay(){++delays;}
};
void lifecycle(){
    constexpr unsigned ordered[]={System,Data,OS};
    auto test=[&](Fault f,unsigned i,UfsRootPhase p,unsigned n,unsigned lost=System){
        Gate gate;
        assert(gate.acquire() && !gate.acquire());
        Fixture ops{f,i};ops.lost=lost;
        auto r=run(ops);
        assert(r.phase==p && r.published==n && ops.launched==n);
        for(unsigned j=0;j<n;j++)assert(ops.order[j]==ordered[j]);
        for(unsigned j=0;j<3;j++)assert(ops.registered[j]==ops.attached[j] && ops.registered[j]==ops.running[j]);
        if(!n)gate.releaseEmpty();
        assert(gate.acquire()==!n);
        assert(ops.stopped==unsigned(f==Fault::Current||f==Fault::LostDuring));
        assert(ops.delays==((f==Fault::Timeout||f==Fault::Late)?300u:0u));
        ++lifeCases;
    };
    using P=UfsRootPhase;
    test(Fault::None,Total,P::Complete,3);
    test(Fault::Validate,Total,P::Identity,0);
    test(Fault::Schedule,Total,P::Schedule,0);
    for(unsigned j=0;j<3;j++){
        auto i=ordered[j];
        test(Fault::Prepare,i,P::Prepare,0);
        test(Fault::Attach,i,P::Prepare,0);
        test(Fault::Begin,i,P::Start,j);
        test(Fault::Current,i,P::Start,j);
        test(Fault::Timeout,i,P::Media,j+1);
        test(Fault::Duplicate,i,P::Media,j+1);
        test(Fault::Late,i,P::Complete,3);
        for(unsigned k=0;k<j;k++){
            test(Fault::LostBefore,i,P::Start,j,ordered[k]);
            test(Fault::LostDuring,i,P::Start,j,ordered[k]);
            test(Fault::LostAfter,i,P::Media,j+1,ordered[k]);
        }
    }
    Gate g;
    std::atomic<unsigned> wins{0};
    std::vector<std::thread> threads;
    for(int i=0;i<32;i++)threads.emplace_back([&](){if(g.acquire())wins++;});
    for(auto &t:threads)t.join();
    assert(wins==1);
}
}
int main(){
    using namespace plrgroup;
    arrays();matching();lifecycle();
    printf("{\"invalid_maps\":%u,\"untouched_on_rejection\":true,\"ancestry_cases\":%u,\"iterator_cases\":%u,\"lifecycle_cases\":%u,\"claimants\":32,\"winners\":1,\"host_only\":true}\n",
          invalidMaps,candidates,cursors,lifeCases);
}
