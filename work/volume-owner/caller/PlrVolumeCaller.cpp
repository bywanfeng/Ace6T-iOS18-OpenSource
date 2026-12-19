// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <pexpert/device_tree.h>
#include <pexpert/pexpert.h>
#include <pexpert/arm64/boot.h>
#include <machine/machine_routines.h>
#include <vm/pmap.h>
#include "PlrVolumeCheck.hpp"
#include "PlrVolumePages.h"
#include "PlrInbox.hpp"

extern "C" boolean_t pmap_valid_page(ppnum_t);
IOReturn plr_supply_volumes(OSObject *,const plrgroup::Inventory *);

namespace {
struct Offer { OSObject *owner; plrvol::Lease lease; };
PlrInbox<Offer> pending;
struct KernelMapper {
    uint8_t *map(uint64_t pa,uint64_t n,bool rw) {return PlrMapVolumePages(pa,n,rw);}
    void remove(uint8_t *va,uint64_t n){PlrUnmapVolumePages(va,n);}
    void yield(unsigned){IOSleep(1);}
};

#include "PlrBootPage.inc"
bool verifyBoot(const plrvol::Lease &pins,plrvol::Verified &v){
    static_assert(sizeof(boot_args)==0x480 && PLR_ARGS_PAGE==4096);
    uint64_t pa=0;
    const void *args=PlrOriginalBootPage(pa);
    if(!args)return false;
    DTEntry chosen=nullptr;
    const void *wire=nullptr;
    unsigned bytes=0;
    return SecureDTLookupEntry(nullptr,"/chosen",&chosen)==kSuccess &&
           SecureDTGetProperty(chosen,PLR_FW_PROPERTY,&wire,&bytes)==kSuccess &&
           plrvol::validate(pins,args,pa,wire,bytes,v);
}
void drop(Offer *p) {
    p->owner->release();
    IOFreeType(p,Offer);
}
}

// Only the board's live reservation owner may submit. Metadata is copied,
// while the retained object keeps the original DRAM lock and DMA exclusion.
IOReturn plr_offer_volume_lease(OSObject *owner,const plrvol::Lease *pins){
    if(!owner || !pins || pins->count!=PLR_FW_COUNT || !pins->epoch)return kIOReturnBadArgument;
    auto *p=IOMallocType(Offer);
    if(!p)return kIOReturnNoMemory;
    p->lease=*pins;
    p->owner=owner;
    owner->retain();
    if(!pending.offer(p)){drop(p);return kIOReturnBusy;}
    return kIOReturnSuccess;
}

class PlrMappedVolumes final : public OSObject {
    OSDeclareDefaultStructors(PlrMappedVolumes)
    OSObject *owner=nullptr;
    plrvol::Verified *state=nullptr;
public:
    IOReturn supply(const Offer &p){
        if(!OSObject::init())return kIOReturnNoMemory;
        state=IOMallocType(plrvol::Verified);
        if(!state)return kIOReturnNoMemory;
        bzero(state,sizeof(*state));
        if(!verifyBoot(p.lease,*state))return kIOReturnBadArgument;
        owner=p.owner;
        owner->retain();
        KernelMapper mapper;
        if(!plrvol::populate(*state,mapper))return kIOReturnVMError;
        // plr_supply_volumes copies the inventory and retains this object.
        // The normal provider verifies every mapping before publication.
        return plr_supply_volumes(this,&state->inventory);
    }
    void free() override {
        if(state){
            KernelMapper mapper;
            plrvol::unwind(state->inventory,mapper);
            IOFreeType(state,plrvol::Verified);
            state=nullptr;
        }
        OSSafeReleaseNULL(owner);
        OSObject::free();
    }
};
OSDefineMetaClassAndStructors(PlrMappedVolumes,OSObject)

void plr_dispatch_volume_lease(bool closing,bool active){
    Offer *p=closing?pending.close():pending.poll();
    if(!p)return;
    if(active){
        auto *m=new PlrMappedVolumes;
        IOReturn status=kIOReturnNoMemory;
        if(m){
            status=m->supply(*p);
            m->release();
        }
        IOLog("PLR volume lease result %x\n",status);
    }
    drop(p);
}
