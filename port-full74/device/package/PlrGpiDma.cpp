// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrGpi.hpp"

namespace plrgpi {
namespace {
constexpr unsigned page=4096;

bool held(const Channel &c) {return c.held(c.ctx,c.generation);}

bool pages(Link &s) {
    const auto &c=s.lane;
    const auto &d=c.dma;
    const auto *r=c.config.ring;
    // One descriptor page. TX [0,1K), RX [1K,2K), events [2K,4K).
    auto base=reinterpret_cast<uintptr_t>(r[0].words);
    if(!d.resolve || !d.arm || !d.io || !d.visibility || !d.visibility->publish_table_page ||
       (base|r[0].map.iova)%page || c.txIO>=c.rxIO)return false;
    for(unsigned i=1;i<3;i++)
        if(reinterpret_cast<uintptr_t>(r[i].words)!=base+1024*i ||
           r[i].map.iova!=r[0].map.iova+1024*i)return false;

    const volatile void *cpu[]={r[0].words,c.tx,c.rx};
    const uint64_t io[]={r[0].map.iova,c.txIO,c.rxIO};
    for(unsigned i=0;i<3;i++) {
        uint64_t pa=0;
        if(!held(c) || !d.resolve(c.ctx,c.generation,cpu[i],&pa) ||
           !pa || pa%page || pa>=(1ULL<<48))return false;
        for(unsigned j=0;j<i;j++)if(s.pages[j].physical==pa)return false;
        const unsigned rw=ArmSmmu4KRead|ArmSmmu4KWrite;
        s.pages[i]={io[i],pa,page,i==1?unsigned(ArmSmmu4KRead):rw,1,3};
    }
    return true;
}

bool inspect(const Link &s,const Domain &d,unsigned sid,unsigned first,unsigned count) {
    const auto &c=s.lane;
    if(!held(c) || !d.arena || !d.state || !d.context || !d.route ||
       d.state->detached || d.context->ttbr0_switched || d.route->count!=1 ||
       d.route->streams[0].sid!=sid)return false;
    ArmSmmu4KLiveRegion region{d.arena,d.state,s.pages+first,count};
    ArmSmmu4KLiveResult audit{};
    ArmSmmu4KStreamResult streams{};
    if(ArmSmmu4KLiveAuditContext(d.context,&region,nullptr,&audit) || !audit.complete)return false;
    const auto *pool=d.arena->pages;
    for(const auto &p:s.pages)if(pool->overlaps(pool->cookie,p.physical,page))return false;
    for(unsigned i=first;i<(first?3u:1u);i++) {
        const auto &p=s.pages[i];
        if(p.physical>=(1ULL<<d.arena->config.output_bits) || p.iova<d.arena->iova ||
           p.iova-d.arena->iova>=d.arena->bytes)return false;
    }
    return held(c) && !ArmSmmu4KObserveStreams(c.dma.io,d.route,d.context,&streams)
        && streams.streams_verified==1 &&
           (!d.state->generation || d.state->context_offset==streams.context.context_offset);
}

bool verified(const Link &s,unsigned mapped) {
    const auto &a=s.lane.dma.rings,&b=s.lane.dma.data;
    return inspect(s,a,0xb6,0,mapped>=1?1:0) && inspect(s,b,0xa3,1,mapped==2?2:0) &&
           a.route->bank!=b.route->bank && a.context->asid!=b.context->asid &&
           a.arena->pages!=b.arena->pages &&
           a.arena->config.table_physical!=b.arena->config.table_physical &&
           !a.arena->pages->overlaps(a.arena->pages->cookie,b.arena->config.table_physical,page) &&
           !b.arena->pages->overlaps(b.arena->pages->cookie,a.arena->config.table_physical,page) &&
           held(s.lane);
}

ArmSmmu4KStatus change(const Link &s,const Domain &d,unsigned first,unsigned count,bool map) {
    const auto &c=s.lane;
    if(!held(c))return ArmSmmu4KStateMismatch;
    const auto *range=s.pages+first;
    ArmSmmu4KLiveRegion region{d.arena,d.state,range,map?0u:count};
    ArmSmmu4KLiveResult result{};
    auto rc=ArmSmmu4KLiveUpdateContextBatch(c.dma.io,d.route->bank,d.context,&region,nullptr,
        0,c.dma.visibility,range,count,map,c.config.pollLimit,&result);
    if(rc)return rc;
    return result.complete && !result.must_retain_resources && result.translation_removed==!map
        ? ArmSmmu4KSuccess : ArmSmmu4KStateMismatch;
}

bool drop(const Link &s,unsigned mapped) {
    const auto &d=s.lane.dma;
    if(!verified(s,mapped))return false;
    if(mapped==2 && (change(s,d.data,1,2,false) || !verified(s,1)))return false;
    return !change(s,d.rings,0,1,false) && verified(s,0);
}
}

Start mapAndArm(Link &s) {
    const auto &c=s.lane;
    if(!pages(s) || !verified(s,0))return Start::Refused;
    // Capacity is the kit's documented refusal before any leaf store.
    // Any ambiguous mutation retains pages, tables and both domain leases.
    auto rc=change(s,c.dma.rings,0,1,true);
    if(rc==ArmSmmu4KCapacity && verified(s,0))return Start::Refused;
    if(rc || !verified(s,1))return Start::Uncertain;
    rc=change(s,c.dma.data,1,2,true);
    if(rc==ArmSmmu4KCapacity && drop(s,1))return Start::Refused;
    if(rc || !verified(s,2) || c.config.ops.check(c.ctx) || !held(c))return Start::Uncertain;
    auto result=c.dma.arm(c.ctx,c.generation,c.config);
    if(result==Start::Refused && !drop(s,2))return Start::Uncertain;
    return result;
}

bool unmapStopped(Link &s) {
    return plr_gpi_state(&s.queue)==PLR_GPI_DRAINED && drop(s,2);
}
}
