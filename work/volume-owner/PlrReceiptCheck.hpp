// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrHandoff.hpp"
#include "PlrReceipt.h"

namespace plrowner {
// Caller guarantees a frozen, pinned inventory plus independent evidence of
// alias and DMA exclusion throughout use. The argument page and /chosen
// describe allocations. Neither grants permission to create new mappings.
inline bool matches(const PlrReceipt &ledger,const plrgroup::Inventory &inv) {
    if(!ledger.epoch || ledger.epoch!=inv.reservationEpoch ||
       ledger.epoch!=inv.mappingEpoch || inv.xnu.at!=ledger.xnu.at ||
       inv.xnu.bytes!=ledger.xnu.size || inv.reserved!=PLR_FW_COUNT ||
       inv.mapped!=PLR_FW_COUNT)return false;
    uint64_t seen=0;
    for(unsigned k=0;k<PLR_FW_COUNT;k++){
        const auto &h=ledger.held[k];
        if(h.slot>=PLR_FW_COUNT || (seen&(1ULL<<h.slot)) ||
           h.use!=(h.slot<PLR_FW_IMAGES?1u:2u) ||
           h.bytes!=plrgroup::need(h.slot))return false;
        seen|=1ULL<<h.slot;
        const auto &m=inv.maps[h.slot];
        if(h.slot!=m.slot || !m.address || m.aliases || m.dmaMappings ||
           m.extent.at!=h.at || m.extent.bytes!=h.bytes ||
           m.access!=(h.slot<PLR_FW_IMAGES?plrgroup::read:plrgroup::read|plrgroup::write))return false;
        unsigned owners=0;
        for(unsigned j=0;j<inv.reserved;j++){
            const auto &r=inv.regions[j];
            if(r.slot!=h.slot)continue;
            if(r.extent.at!=h.at || r.extent.bytes!=h.bytes ||
               unsigned(r.use)!=h.use || r.generation!=ledger.epoch)return false;
            ++owners;
        }
        if(owners!=1)return false;
    }
    return seen==PLR_RECEIPT_ALL;
}
template<class Inspect>
bool checkLive(const PlrReceipt &receipt,const plrgroup::Inventory &inv,Inspect &inspect){
    if(!matches(receipt,inv))return false;
    for(unsigned i=0;i<inv.mapped;i++){
        const auto &m=inv.maps[i];
        if(!plrstage::range(m.address,m.extent.bytes) ||
           (uintptr_t(m.address)&(PLR_FW_GRANULE-1)) ||
           !plrgroup::valid(m.extent))return false;
        for(uint64_t off=0;off<m.extent.bytes;off+=4096){
            const uintptr_t va=reinterpret_cast<uintptr_t>(m.address)+off;
            if(!inspect.page(va,m.extent.at+off,i>=PLR_FW_IMAGES))return false;
        }
        inspect.yield(i);
    }
    return true;
}
}
