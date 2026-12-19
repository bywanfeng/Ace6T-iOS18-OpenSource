// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrLiveDisplay.hpp"
#include <IOKit/IOLib.h>
#include <libkern/c++/OSArray.h>
#include <pexpert/pexpert.h>

class PlrLiveDisplay final : public IOService {
    OSDeclareDefaultStructors(PlrLiveDisplay)
    plrlive::Grant grant{};
    IODeviceMemory *range=nullptr;
    IOService *published=nullptr;
    unsigned held=0;
    bool opened=false;
    bool online() {
        return __atomic_load_n(&held,__ATOMIC_ACQUIRE) && !isInactive() &&
            !grant.controller->isInactive() && !grant.renderer->isInactive() &&
            getProvider()==grant.controller && grant.controller->isOpen(this) &&
            grant.controller->getDeviceMemoryWithIndex(0)==range &&
            grant.running(grant.controller,this,grant.generation);
    }
    void dropPin() {
        if(__atomic_exchange_n(&held,0u,__ATOMIC_ACQ_REL))
            grant.unpin(grant.controller,this,grant.generation);
    }
    static bool pin(IOService *hardware,IOService *client) {
        auto *self=OSDynamicCast(PlrLiveDisplay,hardware);
        return self && self->isOpen(client) && self->online();
    }
    static void unpin(IOService *hardware,IOService *client) {
        auto *self=OSDynamicCast(PlrLiveDisplay,hardware);
        if(self && self->isOpen(client))self->dropPin();
    }
    static uint64_t prepare(IOService *hardware,IOService *publisher,OSObject *surface) {
        auto *self=OSDynamicCast(PlrLiveDisplay,hardware);
        if(!self || !self->isOpen(publisher) || !self->online())return 0;
        auto &g=self->grant;
        const uint64_t ticket=g.read(g.renderer,surface);
        if(!ticket)return 0;
        const auto status=self->online()?
            plrdisplayowner::offerFrame(publisher,g.renderer,surface,ticket):kIOReturnNotReady;
        if(status==kIOReturnSuccess)return ticket;
        g.done(g.renderer,surface,ticket,status);
        return 0;
    }
    static IOReturn refresh(IOService *hardware,IOService *publisher,IOMemoryMap *map,uint64_t ticket) {
        auto *self=OSDynamicCast(PlrLiveDisplay,hardware);
        if(!self || !ticket || !map || !self->isOpen(publisher) || !self->online() ||
           map->getMemoryDescriptor()!=self->range)return kIOReturnNotReady;
        auto &g=self->grant;
        uint64_t ack=0;
        const auto r=g.present(g.controller,self,g.generation,map,ticket,&ack);
        if(r!=kIOReturnSuccess)return r;
        return ack==ticket && self->online()?kIOReturnSuccess:kIOReturnNotReady;
    }
    bool handleOpen(IOService *client, IOOptionBits flags,void *arg) override {
        return client && !flags && !arg && client->getProvider()==this &&
            client->metaCast("PlrGopPublisher") && online() &&
            IOService::handleOpen(client,flags,arg);
    }
    IOReturn connect(IOService *controller) {
        opened=controller->open(this);
        if(!opened)return kIOReturnNotOpen;
        plrlive::Grant g{};
        IOReturn status=controller->callPlatformFunction(plrlive::copyGrant,false,this,&g,nullptr,nullptr);
        if(status!=kIOReturnSuccess)return status;
        if(g.controller!=controller || !g.renderer || g.renderer==this ||
           g.renderer->isInactive() || !g.generation || !g.pin || !g.running || !g.unpin ||
           !g.read || !g.done || !g.present || !plrdisplayowner::consoleMatches(g.mode))
            return kIOReturnBadArgument;
        grant=g;
        if(!g.pin(controller,this,g.generation))return kIOReturnNotReady;
        __atomic_store_n(&held,1u,__ATOMIC_RELEASE);
        range=controller->getDeviceMemoryWithIndex(0);
        IOByteCount span=0;
        if(!range || range->getLength()!=g.mode.bytes ||
           range->getPhysicalSegment(0,&span,kIOMemoryMapperNone)!=g.mode.physical ||
           span<g.mode.bytes || !online())return kIOReturnNotReady;
        auto *ranges=OSArray::withCapacity(1);
        if(!ranges)return kIOReturnNoMemory;
        if(ranges->setObject(range))setDeviceMemory(ranges);
        ranges->release();
        if(getDeviceMemoryWithIndex(0)!=range || !online())return kIOReturnNotReady;
        plrdisplayowner::Panel panel{this,g.renderer,g.mode,pin,pin,unpin,g.done,prepare,refresh};
        return plrdisplayowner::publishPanel(panel,&published);
    }
    void disconnect(IOService *controller) {
        // IOKit terminates our display and scanout children before this stop.
        OSSafeReleaseNULL(published);
        dropPin();
        if(opened){controller->close(this);opened=false;}
    }
public:
    bool start(IOService *controller) override {
        unsigned enabled=0;
        if(!controller || controller->isInactive() || strcmp(controller->getName(),"NativeGOPFramebuffer") ||
           !PE_parse_boot_argn("plr-gop-owner",&enabled,sizeof(enabled)) || enabled!=1 ||
           !IOService::start(controller))return false;
        auto status=connect(controller);
        IOLog("PLR110 panel grant: %x\n",unsigned(status));
        if(status!=kIOReturnSuccess){
            disconnect(controller);
            IOService::stop(controller);
            return false;
        }
        return true;
    }
    void stop(IOService *controller) override {
        disconnect(controller);
        IOService::stop(controller);
    }
};
OSDefineMetaClassAndStructors(PlrLiveDisplay,IOService)
