// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrVolumeLease.hpp"
#include "PlrReceiptCheck.hpp"

namespace plrvol {
struct Verified {
    plrfw::Layout layout;
    PlrReceipt receipt;
    plrgroup::Inventory inventory;
};
inline bool high(uint64_t base,uint64_t bytes) {
    return base >= 0x8c0000000ULL && base < 0xbe0000000ULL &&
           bytes && bytes <= 0xbe0000000ULL - base;
}
// The receipt is in EFI reservation order. The ADT is in streaming order.
// Match both, independently, against a frozen list from the trusted owner
// before attempting any new kernel mapping. Never manufacture pin facts.
inline bool validate(const Lease &lease, const void *args, uint64_t physicalArgs,
                     const void *wire, size_t bytes, Verified &v) {
    const auto &a=v.receipt;
    const auto &l=v.layout;
    auto &inv=v.inventory;
    if (!lease.epoch || lease.count!=PLR_FW_COUNT || inv.reserved || inv.mapped ||
        !plrgroup::valid(lease.xnu) || !high(lease.xnu.at,lease.xnu.bytes) ||
        !PlrReadReceipt(args,PLR_ARGS_PAGE,physicalArgs,&v.receipt) ||
        !plrfw::parse(wire,bytes,v.layout) || l.epoch!=a.epoch || l.epoch!=lease.epoch ||
        l.xnuBase!=a.xnu.at || l.xnuBytes!=a.xnu.size || l.xnuBase!=lease.xnu.at ||
        l.xnuBytes!=lease.xnu.bytes || l.count!=PLR_FW_COUNT) return false;
    uint64_t seen=0,owned=0;
    for(unsigned i=0;i<lease.count;++i) {
        const auto &h=a.held[i];
        if(h.slot>=PLR_FW_COUNT || seen&(1ULL<<h.slot))return false;
        const auto &row=l.ranges[h.slot];
        if(h.at!=row.at || h.bytes!=row.bytes || h.use!=row.use)return false;
        seen|=1ULL<<h.slot;
        const auto &pin=lease.pins[i];
        const auto &r=pin.reservation;
        if(r.slot>=PLR_FW_COUNT || owned&(1ULL<<r.slot) ||
           pin.cache!=Cache::NormalWriteBack || pin.aliases || pin.dmaMappings ||
           !high(r.extent.at,r.extent.bytes) || r.generation!=lease.epoch)return false;
        const auto &fw=l.ranges[r.slot];
        if(r.extent.at!=fw.at || r.extent.bytes!=fw.bytes || unsigned(r.use)!=fw.use)return false;
        owned|=1ULL<<r.slot;
    }
    if(seen!=PLR_RECEIPT_ALL || owned!=PLR_RECEIPT_ALL)return false;
    inv.xnu=lease.xnu;
    inv.reservationEpoch=lease.epoch;
    for(unsigned i=0;i<lease.count;++i) {
        const auto &pin=lease.pins[i];
        const auto &r=pin.reservation;
        inv.regions[i]=r;
        auto &m=inv.maps[r.slot];
        m.extent=r.extent;
        m.slot=r.slot;
        m.aliases=pin.aliases;
        m.dmaMappings=pin.dmaMappings;
    }
    inv.reserved=lease.count;
    return true;
}

template<class Mapper>
void unwind(plrgroup::Inventory &v, Mapper &ops) {
    while(v.mapped){
        auto &m=v.maps[--v.mapped];
        ops.remove(m.address,m.extent.bytes);
        m.address=nullptr;
        m.access=0;
    }
    v.mappingEpoch=0;
}

// On failure the mapper removes any incomplete last segment. The caller
// still owns the lease while all complete segments unwind in reverse order.
template<class Mapper>
bool populate(Verified &v, Mapper &ops) {
    auto &inv=v.inventory;
    if(inv.reserved!=PLR_FW_COUNT || inv.mapped || inv.mappingEpoch ||
       !inv.reservationEpoch || inv.reservationEpoch!=v.receipt.epoch)return false;
    for(unsigned i=0;i<inv.reserved;++i){
        auto &m=inv.maps[i];
        const bool writable=i>=PLR_FW_IMAGES;
        m.address=ops.map(m.extent.at,m.extent.bytes,writable);
        if(!m.address){unwind(inv,ops);return false;}
        m.access=plrgroup::read|(writable?plrgroup::write:0u);
        ++inv.mapped;
        if((uintptr_t(m.address)&(PLR_FW_GRANULE-1)) ||
           !plrstage::range(m.address,m.extent.bytes)){
            unwind(inv,ops);return false;
        }
        for(unsigned k=0;k<i;++k){
            const auto &previous=inv.maps[k];
            if(plrstage::overlap(m.address,m.extent.bytes,previous.address,previous.extent.bytes)){
                unwind(inv,ops);return false;
            }
        }
        ops.yield(i);
    }
    inv.mappingEpoch=inv.reservationEpoch;
    if(!plrowner::matches(v.receipt,inv)){unwind(inv,ops);return false;}
    return true;
}
}
