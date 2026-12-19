// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrLease.hpp"
#include "PlrWire.h"

namespace plrfw {
using Layout=PLR_FW_LAYOUT;
using Range=PLR_FW_RANGE;
constexpr size_t recordBytes=PLR_FW_BYTES;
static_assert(plrgroup::granule==PLR_FW_GRANULE && PLR_FW_COUNT<=plrgroup::maxMaps,
              "lease and wire ABI differ");
static_assert(unsigned(plrgroup::Use::Immutable)==1 && unsigned(plrgroup::Use::Scratch)==2,
              "unexpected lease use codes");

// Input must stay pinned and constant. Output contains only numbers. Parse
// after authenticating the platform handoff, never as authority to map RAM.
inline bool parse(const void *record,size_t bytes,Layout &layout) {
    if(bytes!=recordBytes || !plrstage::range(record,bytes) ||
       plrstage::overlap(record,bytes,&layout,sizeof(layout)))return false;
    auto p=static_cast<const uint8_t *>(record);
    if(!plr_OS.pieces || !plr_SystemOS.pieces || plr_OS.pieces>PLR_MAX_SEGMENTS ||
       plr_SystemOS.pieces>PLR_MAX_SEGMENTS || plrstage::slots()!=PLR_FW_IMAGES ||
       PlrFwRead(p,8)!=PLR_FW_TAG || PlrFwRead(p+8,4)!=PLR_FW_VERSION ||
       PlrFwRead(p+12,4)!=recordBytes || PlrFwRead(p+16,4)!=PLR_FW_GRANULE ||
       PlrFwRead(p+20,4)!=PLR_FW_COUNT || PlrFwRead(p+60,4) ||
       PlrFwRead(p+PLR_FW_CRC_AT,4)!=PlrFwCrc(p))return false;
    for(size_t i=PLR_FW_HEADER+PLR_FW_STRIDE*PLR_FW_COUNT;i<bytes;i++)if(p[i])return false;
    const uint64_t epoch=PlrFwRead(p+24,8);
    const plrgroup::Interval xnu={PlrFwRead(p+32,8),PlrFwRead(p+40,8)};
    if(!epoch || !xnu.at || xnu.bytes!=PLR_FW_XNU || !plrgroup::valid(xnu))return false;
    uint64_t sum=0;
    for(unsigned i=0;i<PLR_FW_COUNT;i++) {
        auto q=p+PLR_FW_HEADER+i*PLR_FW_STRIDE;
        const plrgroup::Interval r={PlrFwRead(q,8),PlrFwRead(q+8,8)};
        const bool image=i<PLR_FW_IMAGES;
        const auto spec=image?plrstage::expected(i):plrstage::Expected{};
        if((image && (!spec.bytes || !spec.sha || spec.bytes>PLR_SEGMENT_MAX)) ||
           PlrFwRead(q+16,8)!=spec.bytes || PlrFwRead(q+24,4)!=i ||
           PlrFwRead(q+28,4)!=(image?1u:2u) || !r.at || !plrgroup::valid(r) ||
           r.bytes!=plrgroup::need(i) || plrgroup::crosses(r,xnu))return false;
        for(unsigned k=0;k<32;k++)if(q[32+k]!=(image?spec.sha[k]:0))return false;
        for(unsigned j=0;j<i;j++){
            auto prior=p+PLR_FW_HEADER+j*PLR_FW_STRIDE;
            if(plrgroup::crosses(r,{PlrFwRead(prior,8),PlrFwRead(prior+8,8)}))return false;
        }
        sum+=spec.bytes;
    }
    if(sum!=PlrFwRead(p+48,8))return false;
    // No output is touched until every check above has passed.
    layout.epoch=epoch;layout.xnuBase=xnu.at;layout.xnuBytes=xnu.bytes;
    layout.count=PLR_FW_COUNT;
    for(unsigned i=0;i<layout.count;i++) {
        auto q=p+PLR_FW_HEADER+i*PLR_FW_STRIDE;
        layout.ranges[i]={PlrFwRead(q,8),PlrFwRead(q+8,8),i,i<PLR_FW_IMAGES?1u:2u};
    }
    return true;
}

// live must be obtained independently. The consumer must still call
// plrgroup::inspect/derive to check the KVA, permissions, aliases and DMA.
inline bool validate(const void *record,size_t bytes,const plrgroup::Inventory &live) {
    Layout layout;
    if(!parse(record,bytes,layout) || live.reservationEpoch!=layout.epoch ||
       live.mappingEpoch!=layout.epoch || live.xnu.at!=layout.xnuBase ||
       live.xnu.bytes!=layout.xnuBytes || live.reserved!=layout.count ||
       live.mapped!=layout.count)return false;
    uint64_t seen=0;
    for(unsigned i=0;i<layout.count;i++){
        const auto &m=live.maps[i];
        const auto &r=live.regions[i];
        if(r.slot>=layout.count || (seen&(1ULL<<r.slot)) || r.generation!=layout.epoch ||
           unsigned(r.use)!=layout.ranges[r.slot].use || r.extent.at!=layout.ranges[r.slot].at ||
           r.extent.bytes!=layout.ranges[r.slot].bytes || m.slot!=i ||
           m.extent.at!=layout.ranges[i].at || m.extent.bytes!=layout.ranges[i].bytes)return false;
        seen|=1ULL<<r.slot;
    }
    return true;
}
}
