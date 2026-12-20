// SPDX-License-Identifier: BSD-2-Clause-Patent
// Test an instrumented read-only window. No physical address or I/O.
#include "PlrSmemPeers.hpp"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace plrmpss;
namespace {
constexpr unsigned top = smem::kTable, start = 0x10000, region = 0x30000, first = top+32;
constexpr smem::Observation noRx{smem::NoInbound,12,0,0};
static unsigned ram[smem::kBytes/4];
static bool allowed[smem::kBytes/4];
unsigned at(unsigned i) { return start+region*i; }
unsigned slot(unsigned i) { return first+48*i; }
unsigned &w(unsigned off) {
    assert(!(off&3) && off<smem::kBytes);
    return ram[off/4];
}
void permit(unsigned off,unsigned value) {
    w(off) = value;
    allowed[off/4] = true;
}
void init(unsigned n=3) {
    memset(ram,0xa5,sizeof(ram));
    memset(allowed,0,sizeof(allowed));
    permit(top,0x434f5424); permit(top+4,1); permit(top+8,n);
    for (unsigned i=0;i<n;i++) {
        permit(slot(i),0); permit(slot(i)+4,0); permit(slot(i)+12,0xfffefffe);
    }
}
void peer(unsigned i,unsigned mask,unsigned reverse=0,unsigned extras=0) {
    unsigned p=at(i), t=slot(i);
    const unsigned host=(i==0?1u:i==1?2u:13u), pair=reverse?host:host<<16;
    permit(t,p); permit(t+4,region); permit(t+12,pair);
    permit(p,0x54525024); permit(p+4,pair); permit(p+8,region); permit(p+16,region);
    unsigned head=p+32;
    auto item=[&](unsigned id,unsigned size,unsigned pad) {
        const unsigned padded=(size+7)&~7u;
        permit(head,(id<<16)|0xa5a5); permit(head+4,padded);
        permit(head+8,(pad<<16)|(padded-size));
        head+=16+pad+padded;
    };
    if(mask&1)item(i==0?428:i==1?429:616,340,0);
    if(mask&2)item(i==0?435:i==1?443:617,340,8);
    if(mask&4)item(478,32,0);
    if(mask&8)item(479,16384,0);
    if(mask&16)item(480,16384,0);
    for(unsigned j=0;j<extras;j++)item(30+j,64,16);
    permit(p+12,head-p);
}
void fixture() {
    init(); peer(0,12); peer(1,31); peer(2,12,1);
}
struct Read {
    unsigned change=~0u, replacement=0, trigger=1;
    mutable unsigned touched=0, hits=0;
    unsigned operator()(unsigned off) const {
        assert(!(off&3) && off<smem::kBytes && allowed[off/4]);
        ++touched;
        if(off==change && ++hits==trigger)return replacement;
        return w(off);
    }
};
unsigned refusals=0;
void bad(unsigned off, unsigned value, unsigned code, bool all=false) {
    unsigned original=w(off);
    w(off)=value;
    Read rd{};
    auto info=peers::compare(rd,noRx);
    assert(info.adsp==code && !info.aitems && rd.touched<=2048);
    if(all)assert(info.ref==code && info.wpss==code && !info.witems);
    w(off)=original;
    ++refusals;
}

void bench(unsigned repeats,const char *label) {
    Read rd{};
    auto info=peers::compare(rd,noRx);
    assert(info.ref==0 && info.adsp==0 && info.wpss==0 && rd.touched<=2048);
    const volatile uint8_t *ptr=reinterpret_cast<const volatile uint8_t *>(ram);
    uint64_t tally=0;
    std::vector<uint64_t> samples;
    for(unsigned b=0;b<101;b++) {
        const auto begin=std::chrono::steady_clock::now();
        for(unsigned i=0;i<repeats;++i) {
            const auto result=peers::observe(ptr,smem::kBytes,noRx);
            tally+=result.aitems+result.witems+result.ref;
        }
        const auto elapsed=std::chrono::steady_clock::now()-begin;
        samples.push_back(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count())/repeats);
    }
    assert(tally==uint64_t(info.aitems+info.witems)*101*repeats);
    std::sort(samples.begin(),samples.end());
    std::printf("host RAM %s 32-bit reads=%u median=%llu ns p95=%llu ns, excluding IOLog\n",
        label,rd.touched,(unsigned long long)samples[50],(unsigned long long)samples[95]);
}
} // anonymous

int main(){
    const uint8_t *bytes=reinterpret_cast<const uint8_t *>(ram);
    assert(peers::observe(nullptr,smem::kBytes,noRx).ref==peers::Window);
    assert(peers::observe(bytes+1,smem::kBytes,noRx).ref==peers::Window);
    assert(peers::observe(bytes,smem::kBytes-4,noRx).ref==peers::Window);
    assert(peers::observe(reinterpret_cast<const uint8_t *>(~uintptr_t(3)),smem::kBytes,noRx).ref==peers::Window);
    for(unsigned i=0;i<32;i++){
        for(unsigned j=0;j<32;j++){
            init(); peer(0,12,(i+j)&1); peer(1,i,j&1); peer(2,j,i&1);
            const auto observed=smem::snapshot(bytes,smem::kBytes);
            assert(observed.result==smem::NoInbound && observed.items==12);
            Read rd{};
            auto result=peers::compare(rd,observed);
            assert(!result.ref && !result.adsp && !result.wpss && result.aitems==i && result.witems==j);
            assert(rd.touched<=2048);
        }
    }
    fixture();
    bad(top,0,peers::Table,true);
    bad(top+4,2,peers::Table,true);
    bad(top+8,85,peers::Table,true);
    bad(top+8,0,peers::Table,true);
    bad(slot(1),0,peers::Partition);
    bad(slot(1),8,peers::Partition);
    bad(slot(1),at(1)+4,peers::Partition);
    bad(slot(1),at(2),peers::Partition);
    bad(slot(1),at(2)-8,peers::Partition);
    bad(slot(1),top,peers::Partition);
    bad(slot(1)+4,0xfffffff8u,peers::Partition);
    bad(slot(1)+4,32,peers::Partition);
    bad(slot(1)+12,0x10002,peers::Missing);
    bad(at(1),0,peers::Partition);
    bad(at(1)+4,1,peers::Partition);
    bad(at(1)+8,region+8,peers::Partition);
    bad(at(1)+12,28,peers::Partition);
    bad(at(1)+12,region+8,peers::Partition);
    bad(at(1)+16,region+8,peers::Partition);
    bad(at(1)+16,region-64,peers::Cached);
    bad(at(1)+12,40,peers::List);
    bad(at(1)+32,0,peers::List);
    bad(at(1)+32,(443u<<16)|0xa5a5,peers::List);
    bad(at(1)+36,0,peers::List);
    bad(at(1)+36,~3u,peers::List);
    bad(at(1)+36,7,peers::List);
    bad(at(1)+40,0xfffc0000u,peers::List);
    bad(at(1)+40,344,peers::List);
    bad(at(1)+40,0x00020000u,peers::List);
    // If a canary is bad, even the following header words must not be read.
    allowed[(at(1)+36)/4]=false;
    bad(at(1)+32,0,peers::List);
    fixture();
    assert(peers::compare(Read{at(1)+12,44,2},noRx).adsp==peers::Changed);
    assert(peers::compare(Read{at(2)+16,region-64,2},noRx).wpss==peers::Changed);
    assert(peers::compare(Read{slot(1),at(2),2},noRx).adsp==peers::Changed);
    assert(peers::compare(Read{top+8,2,2},noRx).ref==peers::Changed);
    assert(peers::compare(Read{}, {smem::Changed,0,0,0}).ref==peers::Mismatch);
    assert(peers::compare(Read{}, {smem::Valid,12,2,0}).ref==peers::Mismatch);
    peer(0,28);
    assert(peers::compare(Read{}, noRx).ref==peers::Mismatch);
    init(4); peer(0,12); peer(1,12); peer(2,12);
    w(slot(3))=0x180000; w(slot(3)+4)=4096; w(slot(3)+12)=2;
    assert(peers::compare(Read{},noRx).adsp==peers::Partition);
    init(3); peer(0,12); peer(1,12,0,63); peer(2,12);
    assert(peers::compare(Read{},noRx).adsp==peers::List);
    init(1); peer(0,12);
    auto miss=peers::compare(Read{},noRx);
    assert(miss.ref==0 && miss.adsp==peers::Missing && miss.wpss==peers::Missing);
    std::printf("PASS 1024 peer masks, two TOC orders, %u rejected edits, races, budget and disjointness\n",refusals);
    fixture(); bench(256,"three edges (2/5/2 entries)");
    init(84); peer(0,12,0,62); peer(1,31,0,59); peer(2,31,1,59);
    bench(32,"84 TOC entries, 64 item headers each");
}
