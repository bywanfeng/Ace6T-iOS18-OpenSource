// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrReceive.hpp"
// One trusted provider owns both the reserved extents and the independent
// record of the active mappings. No raw boot parameter is decoded here.
// Addresses in the physical inventory are compared as integers only.
namespace plrgroup {
using plrstage::slots;
constexpr size_t maxMaps=plrstage::maxSlots+2;
constexpr size_t granule=plrstage::align;
constexpr size_t table=plrdata::pointers, pool=256*plrdata::MiB;
struct Interval { uint64_t at, bytes; };
enum class Use : unsigned { Unavailable, Immutable, Scratch };
struct Reservation {
    Interval extent;
    uint64_t generation;
    Use use;
    unsigned slot;
};
struct Mapping {
    Interval extent;
    uint8_t *address;
    unsigned access;
    unsigned aliases;
    unsigned dmaMappings;
    unsigned slot;
};
constexpr unsigned read=1, write=2;
struct Inventory {
    uint64_t reservationEpoch, mappingEpoch;
    Interval xnu;
    unsigned reserved, mapped;
    Reservation regions[maxMaps];
    Mapping maps[maxMaps];
};
struct Inputs { plrstage::Storage roots; plr_volatile_input data; };
enum class Error { OK, Count, Epoch, Window, Layout, Access, Alias, Owner, Context };
inline bool valid(Interval a) {
    return a.bytes && !((a.at|a.bytes)&(granule-1)) && a.at<=UINT64_MAX-a.bytes;
}
inline bool crosses(Interval a,Interval b){return a.at<b.at+b.bytes && b.at<a.at+a.bytes;}
inline size_t need(unsigned i) {
    return i<slots()?plrstage::rounded(plrstage::expected(i).bytes):(i==slots()?table:pool);
}
// Provider must freeze this record for the whole call, keep the mappings
// pinned while referenced, and ensure both inventories cover all aliases.
inline Error inspect(const Inventory &v,const Inputs &out) {
    if(!plr_OS.pieces || !plr_SystemOS.pieces || plr_OS.pieces>PLR_MAX_SEGMENTS ||
       plr_SystemOS.pieces>PLR_MAX_SEGMENTS || v.mapped!=slots()+2 ||
       v.mapped!=v.reserved || v.mapped>maxMaps)return Error::Count;
    if(!v.reservationEpoch || v.mappingEpoch!=v.reservationEpoch)return Error::Epoch;
    if(!valid(v.xnu) || v.xnu.bytes!=(uint64_t(4)<<30))return Error::Window;
    if(plrstage::overlap(&v,sizeof(v),&out,sizeof(out)))return Error::Context;
    for(unsigned i=0;i<v.mapped;i++){
        auto &m=v.maps[i];
        if(m.slot!=i || !valid(m.extent) || m.extent.bytes!=need(i) ||
           !plrstage::range(m.address,m.extent.bytes) || (uintptr_t(m.address)&(granule-1)))return Error::Layout;
        if(crosses(m.extent,v.xnu))return Error::Window;
        if(m.access!=(i<slots()?read:read|write))return Error::Access;
        if(m.aliases || m.dmaMappings)return Error::Alias;
        if(plrstage::overlap(m.address,m.extent.bytes,&v,sizeof(v)) ||
           plrstage::overlap(m.address,m.extent.bytes,&out,sizeof(out)))return Error::Context;
        for(unsigned j=0;j<i;j++) {
            const auto &prior=v.maps[j];
            if(crosses(m.extent,prior.extent) ||
               plrstage::overlap(m.address,m.extent.bytes,prior.address,prior.extent.bytes))
                return Error::Alias;
        }
        unsigned owners=0;
        for(unsigned j=0;j<v.reserved;j++){
            const auto &r=v.regions[j];
            if(r.slot!=i)continue;
            if(!valid(r.extent) || r.extent.at!=m.extent.at || r.extent.bytes!=m.extent.bytes ||
               r.generation!=v.reservationEpoch ||
               r.use!=(i<slots()?Use::Immutable:Use::Scratch))return Error::Owner;
            ++owners;
        }
        if(owners!=1)return Error::Owner;
    }
    return Error::OK;
}
inline Error derive(const Inventory &v,Inputs &out) {
    auto rc=inspect(v,out);
    if(rc!=Error::OK)return rc; // No output written before all checks pass.
    auto span=[&](unsigned i)->plr_span{return {v.maps[i].address,plrstage::expected(i).bytes};};
    out={};
    auto &s=out.roots;
    s.seed=span(0);
    unsigned k=1;
    for(unsigned i=0;i<2;i++){
        auto &d=i?s.os:s.system;
        d.pieces=i?plr_OS.pieces:plr_SystemOS.pieces;
        d.index=span(k++);d.proof=span(k++);
        for(unsigned j=0;j<d.pieces;j++)d.data[j]=span(k++);
    }
    auto &data=out.data;
    data.seed=s.seed.p;data.seedBytes=s.seed.n;
    data.limit=PlrDataLimit::Sparse256MiB;
    data.pool=PlrDataPool::Reserved;
    data.table={v.maps[k].address,table};
    data.count=1;data.pieces[0]={v.maps[k+1].address,pool};
    return Error::OK;
}
}
