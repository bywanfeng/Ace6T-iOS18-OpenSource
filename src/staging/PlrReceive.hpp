// SPDX-License-Identifier: BSD-2-Clause-Patent
// One-shot, sequential ingress into caller-owned RAM. The transport gets no
// control over a pointer, destination mapping, disk identity or allocation.
// No device I/O, boot services, allocation or kernel state.
#pragma once
#include "plr.h"
#include "PlrVolatileInput.hpp"
namespace plrstage {
constexpr size_t block = 4u<<20, align = 16384;
constexpr unsigned maxSlots = 2*(PLR_MAX_SEGMENTS+2)+1;
struct Span { uint8_t *p; size_t capacity; };
struct Storage {
    plr_input os, system;
    plr_span seed;
};
struct Expected { size_t bytes; const uint8_t *sha; };
inline size_t rounded(size_t n){return (n+align-1)&~(align-1);}
inline unsigned slots(){return 5u+plr_OS.pieces+plr_SystemOS.pieces;}
inline Expected expected(unsigned i){
    if (!i) return {plrdata::packedBytes,plrdata::expectedSHA};
    --i;
    const plr_plan *p=&plr_SystemOS;
    if (i>=p->pieces+2){i-=p->pieces+2;p=&plr_OS;}
    if(i>=p->pieces+2)return {};
    const plr_spec *spec=i==0?&p->index:i==1?&p->proof:&p->data[i-2];
    return {spec->n,spec->hash};
}
inline bool range(const void *p,size_t n){
    return p && n && (uintptr_t)p<=UINTPTR_MAX-n;
}
inline bool overlap(const void *p,size_t n,const void *q,size_t m){
    return (uintptr_t)p<(uintptr_t)q+m && (uintptr_t)q<(uintptr_t)p+n;
}
class Receiver {
    enum class Phase { Empty, Open, Complete, Failed };
    Phase phase=Phase::Empty;
    Span dest[maxSlots]={};
    unsigned slot=0;
    size_t pos=0;
    uint64_t total=0;
    int (*hash)(const void *,size_t,uint8_t[32])=nullptr;
    bool fail(){phase=Phase::Failed;return false;}
    plr_span span(unsigned i) const{return {dest[i].p,expected(i).bytes};}
public:
    // 's' is a trusted inventory of exclusive RAM allocations. The caller
    // must reject physical aliases, reserve every page and preserve ownership.
    bool init(const Span *s,unsigned count,const vr_crypto &crypto){
        if (phase!=Phase::Empty || !s || count>maxSlots || count!=slots() ||
            !range(s,sizeof(Span)*count) || !crypto.sha256)return fail();
        for(unsigned i=0;i<count;++i){
            auto x=expected(i);
            auto p=s[i].p;size_t n=s[i].capacity;
            if(!x.sha || !x.bytes || x.bytes>PLR_SEGMENT_MAX || n!=rounded(x.bytes) ||
               !range(p,n) || ((uintptr_t)p&(align-1)) || overlap(this,sizeof(*this),p,n) ||
               overlap(s,sizeof(Span)*count,p,n))return fail();
            for(unsigned j=0;j<i;j++)if(overlap(s[j].p,s[j].capacity,p,n))return fail();
        }
        for(unsigned i=0;i<count;i++)dest[i]=s[i];
        hash=crypto.sha256;phase=Phase::Open;return true;
    }
    bool consume(unsigned i,uint32_t offset,const uint8_t *bytes,size_t n){
        if (phase!=Phase::Open || slot>=slots() || slot!=i || pos!=offset ||
            !range(bytes,n) || n>block || n>expected(i).bytes-pos ||
            overlap(bytes,n,this,sizeof(*this)))return fail();
        for(unsigned j=0;j<slots();j++)if(overlap(bytes,n,dest[j].p,dest[j].capacity))return fail();
        uint8_t *p=dest[i].p;
        __builtin_memcpy(p+pos,bytes,n);pos+=n;total+=n;
        auto x=expected(i);
        if(pos==x.bytes){
            uint8_t digest[32]={};uint8_t diff=0;
            if (!hash(p,x.bytes,digest))return fail();
            for(unsigned j=0;j<32;j++)diff|=digest[j]^x.sha[j];
            if(diff)return fail();
            for(size_t j=pos;j<dest[i].capacity;j++)p[j]=0;
            pos=0;++slot;
        }
        return true;
    }
    // Once sealed, the provider must remove every writable alias, keep mappings
    // pinned, and call plr_open and the Data seed checks again before use.
    bool finish(Storage &s){
        if(phase!=Phase::Open || pos || slot!=slots() || overlap(&s,sizeof(s),this,sizeof(*this)))return fail();
        for(unsigned i=0;i<slots();i++)if(overlap(&s,sizeof(s),dest[i].p,dest[i].capacity))return fail();
        s={};s.seed=span(0);
        unsigned k=1;
        for(unsigned i=0;i<2;i++){
            auto &d=i?s.os:s.system;
            d.pieces=i?plr_OS.pieces:plr_SystemOS.pieces;
            d.index=span(k++);d.proof=span(k++);
            for(unsigned j=0;j<d.pieces;j++)d.data[j]=span(k++);
        }
        phase=Phase::Complete;return true;
    }
    uint64_t received() const{return total;}
};
}
