// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include "PlrBoardOwner.hpp"
#include "PlrVolumeCheck.hpp"
#include "PlrCarveCheck.h"

namespace {
using namespace plrboard;
struct State {
    Resources ops;
    LockInfo info;
    OSObject *lock;
    OSObject *pages[PLR_FW_COUNT];
    unsigned held,visited;
    bool conflict;
    plrvol::Lease lease;
};
enum : unsigned { Available, Acquiring, Committed, Quarantined };
unsigned phase;
// One-way quarantine retains all capabilities and blocks another adoption.
State *quarantine;
bool overlap(const plrgroup::Interval &x,const plrgroup::Interval &y){
    return x.at<y.at+y.bytes && y.at<x.at+x.bytes;
}
bool inspect(void *ctx,Hazard kind,uint64_t at,uint64_t bytes){
    auto &s=*static_cast<State *>(ctx);
    if(s.conflict || !bytes || at>UINT64_MAX-bytes || s.visited>=4194304 ||
       unsigned(kind)<unsigned(Hazard::OtherCPU) || unsigned(kind)>unsigned(Hazard::NonWriteBack)){
        s.conflict=true;return false;
    }
    ++s.visited;
    const plrgroup::Interval r={at,bytes};
    for(unsigned i=0;i<s.held;i++){
        if(overlap(r,s.lease.pins[i].reservation.extent)){
            s.conflict=true;return false;
        }
    }
    return true;
}
bool valid(const State &s,unsigned slot,const plrgroup::Reservation &r){
    if(r.slot!=slot || r.generation!=s.info.epoch ||
       r.use!=(slot<PLR_FW_IMAGES?plrgroup::Use::Immutable:plrgroup::Use::Scratch) ||
       r.extent.bytes!=plrgroup::need(slot) || !plrgroup::valid(r.extent) ||
       !plrvol::high(r.extent.at,r.extent.bytes) || overlap(r.extent,s.info.xnu))return false;
    for(unsigned i=0;i<slot;i++)if(overlap(r.extent,s.lease.pins[i].reservation.extent))return false;
    return true;
}
}
class PlrBoardVolumeOwner final : public OSObject {
    OSDeclareDefaultStructors(PlrBoardVolumeOwner)
    State *s=nullptr;
public:
    IOReturn submit(const plrboard::Resources &ops){
        if(!OSObject::init())return kIOReturnNoMemory;
        s=IOMallocType(State);
        if(!s)return kIOReturnNoMemory;
        bzero(s,sizeof(*s));
        s->ops=ops;
        s->ops.platform->retain();
        s->lock=ops.lock(ops.platform,&s->info);
        if(!s->lock)return kIOReturnNotReady;
        const LockInfo &info=s->info;
        if(!info.epoch || !info.generation || info.xnu.bytes!=PLR_FW_XNU ||
           !plrgroup::valid(info.xnu) || !plrvol::high(info.xnu.at,info.xnu.bytes) ||
           !ops.current(s->lock,info))return kIOReturnBadArgument;
        auto &lease=s->lease;
        lease.epoch=info.epoch;lease.xnu=info.xnu;
        for(unsigned i=0;i<PLR_FW_COUNT;i++){
            auto &r=lease.pins[i].reservation;
            OSObject *page=ops.claim(s->lock,i,&r);
            if(!page)return kIOReturnNotReady;
            s->pages[s->held++]=page;
            if(page==s->lock || page==ops.platform || !valid(*s,i,r))return kIOReturnBadArgument;
            for(unsigned j=0;j<i;j++)if(s->pages[j]==page)return kIOReturnBadArgument;
            if(!PlrCheckVolumeCarveout(r.extent.at,r.extent.bytes,i>=PLR_FW_IMAGES))
                return kIOReturnBadArgument;
        }
        // Never perform cache operations on a region with an unknown alias.
        if(!ops.enumerate(s->lock,inspect,s) || s->conflict || !ops.current(s->lock,info))
            return kIOReturnNotReady;
        for(unsigned i=0;i<s->held;i++){
            auto &pin=lease.pins[i];
            pin.cache=ops.synchronize(s->lock,s->pages[i],pin.reservation);
            if(pin.cache!=plrvol::Cache::NormalWriteBack)return kIOReturnNotReady;
        }
        s->visited=0;
        if(!ops.enumerate(s->lock,inspect,s) || s->conflict || !ops.current(s->lock,info))
            return kIOReturnNotReady;
        // Only successful, complete walks with zero conflicts justify zero counts.
        lease.count=s->held;
        return plr_offer_volume_lease(this,&lease);
    }
    void free() override {
        if(s){
            if(s->lock && !s->ops.retire(s->lock,s->pages,s->held,s->info)){
                __atomic_store_n(&quarantine,s,__ATOMIC_RELEASE);
                __atomic_store_n(&phase,Quarantined,__ATOMIC_RELEASE);
                s=nullptr;
                IOLog("PLR volume retirement uncertain, reservations retained until reset\n");
            }else{
                while(s->held){--s->held;s->pages[s->held]->release();}
                OSSafeReleaseNULL(s->lock);
                OSSafeReleaseNULL(s->ops.platform);
                IOFreeType(s,State);s=nullptr;
            }
        }
        OSObject::free();
    }
};
OSDefineMetaClassAndStructors(PlrBoardVolumeOwner,OSObject)

IOReturn plr_adopt_volume_resources(const plrboard::Resources &ops){
    if(!ops.platform || !ops.lock || !ops.claim || !ops.synchronize ||
       !ops.enumerate || !ops.current || !ops.retire)return kIOReturnBadArgument;
    unsigned old=Available;
    if(!__atomic_compare_exchange_n(&phase,&old,Acquiring,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
        return kIOReturnBusy;
    auto *owner=new PlrBoardVolumeOwner;
    IOReturn result=kIOReturnNoMemory;
    if(owner){
        result=owner->submit(ops);
        // submit holds a local reference even if dispatch has already drained the offer.
        if(result==kIOReturnSuccess)__atomic_store_n(&phase,Committed,__ATOMIC_RELEASE);
        owner->release();
    }
    old=Acquiring;
    if(result!=kIOReturnSuccess)
        __atomic_compare_exchange_n(&phase,&old,Available,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    return result;
}
