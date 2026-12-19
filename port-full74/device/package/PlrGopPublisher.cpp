// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrGopPublisher.hpp"
#include "PlrCallers.hpp"
#include <IOKit/IOLib.h>
#include <pexpert/pexpert.h>
#include <libkern/c++/OSArray.h>

namespace {
IOService *publisher;
}
class PlrGopPublisher final : public IOService {
    OSDeclareDefaultStructors(PlrGopPublisher)
    using Panel=plrdisplayowner::Panel;
    struct Ticket {
        OSObject *image;
        uint64_t number;
        bool reading;
    };
    Panel panel{};
    IOLock *gate=nullptr;
    IODeviceMemory *range=nullptr;
    Ticket queue[8]{};
    uint64_t latest=0;
    unsigned count=0;
    unsigned pinned=0;
    bool opened=false;
    bool live() {
        return __atomic_load_n(&pinned,__ATOMIC_ACQUIRE) && !isInactive() &&
            !panel.hardware->isInactive() && !panel.renderer->isInactive() &&
            panel.hardware->getDeviceMemoryWithIndex(0)==range &&
            panel.running(panel.hardware,this);
    }
    void deliver(Ticket frame,IOReturn status) {
        panel.consumed(panel.renderer,frame.image,frame.number,status);
        frame.image->release();
    }
    Ticket remove(unsigned i) {
        Ticket item=queue[i];
        for(unsigned j=i+1;j<count;j++)queue[j-1]=queue[j];
        queue[--count]={};
        return item;
    }
    void drain() {
        __atomic_store_n(&pinned,0u,__ATOMIC_RELEASE);
        IOLockLock(gate);
        while(count) {
            const auto dropped=remove(0);
            IOLockUnlock(gate);
            deliver(dropped,kIOReturnNotReady);
            IOLockLock(gate);
        }
        IOLockUnlock(gate);
    }
    static bool claim(IOService *service,IOService *client) {
        auto *self=OSDynamicCast(PlrGopPublisher,service);
        if(!self || !self->isOpen(client) || self->isInactive() ||
           !self->opened || self->panel.hardware->isInactive() || self->panel.renderer->isInactive() ||
           !self->panel.pin(self->panel.hardware,self))return false;
        __atomic_store_n(&self->pinned,1u,__ATOMIC_RELEASE);
        return true;
    }
    static bool running(IOService *service,IOService *client) {
        auto *self=OSDynamicCast(PlrGopPublisher,service);
        return self && self->isOpen(client) && self->live();
    }
    static void releasePanel(IOService *service,IOService *client) {
        auto *self=OSDynamicCast(PlrGopPublisher,service);
        if(!self || !self->isOpen(client))return;
        self->drain();
        self->panel.unpin(self->panel.hardware,self);
    }
    static uint64_t acquireRead(IOService *service,OSObject *surface) {
        auto *self=OSDynamicCast(PlrGopPublisher,service);
        if(!self || !surface || !self->live())return 0;
        // Only a validated pending IOSurface reaches this synchronous pull.
        // Producer completion and offerFrame must precede the read lease.
        const auto ticket=self->panel.prepare(self->panel.hardware,self,surface);
        if(!ticket)return 0;
        IOLockLock(self->gate);
        auto &first=self->queue[0];
        uint64_t n=0;
        if(self->count && first.image==surface && first.number==ticket && !first.reading) {
            first.reading=true;
            n=first.number;
        }
        IOLockUnlock(self->gate);
        if(!n)plrdisplayowner::cancelFrame(self,self->panel.renderer,surface,ticket);
        return n;
    }
    static IOReturn refresh(IOService *service,IOMemoryMap *map,uint64_t number) {
        auto *self=OSDynamicCast(PlrGopPublisher,service);
        if(!self || !number || !self->live())return kIOReturnNotReady;
        IOLockLock(self->gate);
        bool valid=self->count && self->queue[0].reading && self->queue[0].number==number;
        IOLockUnlock(self->gate);
        if(!valid)return kIOReturnNotReady;
        return self->panel.refresh(self->panel.hardware,self,map,number);
    }
    static void releaseRead(IOService *service,OSObject *surface,uint64_t number,IOReturn status) {
        auto *self=OSDynamicCast(PlrGopPublisher,service);
        if(!self || !number || !surface)return;
        IOLockLock(self->gate);
        const auto &first=self->queue[0];
        const bool match=self->count && first.image==surface && first.number==number && first.reading;
        const auto item=match?self->remove(0):Ticket{};
        IOLockUnlock(self->gate);
        if(match)self->deliver(item,status);
    }
    bool handleOpen(IOService *client,IOOptionBits options,void *arg) override {
        return client && client->metaCast("PlrDisplayOwner") && !options && !arg &&
            !client->isInactive() && IOService::handleOpen(client,options,arg);
    }
    void unpublish() {
        if(__atomic_load_n(&publisher,__ATOMIC_ACQUIRE)!=this)return;
        auto *root=IOService::getResourceService();
        auto *item=root?root->copyProperty(plrdisplayowner::resource):nullptr;
        if(item==this)root->removeProperty(plrdisplayowner::resource);
        OSSafeReleaseNULL(item);
        IOService *expected=this;
        __atomic_compare_exchange_n(&publisher,&expected,static_cast<IOService *>(nullptr),false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    }
public:
    using IOService::callPlatformFunction;
    IOReturn callPlatformFunction(const char *name,bool wait,void *a,void *b,void *c,void *d) override {
        if(!name)return kIOReturnBadArgument;
        if(strcmp(name,plrdisplayowner::query))return IOService::callPlatformFunction(name,wait,a,b,c,d);
        if(!a || !b || c || d || wait || !isOpen(static_cast<IOService *>(a)) || isInactive())
            return kIOReturnNotPermitted;
        *static_cast<plrdisplayowner::Resource *>(b)={this,panel.mode,claim,running,releasePanel,acquireRead,refresh,releaseRead};
        return kIOReturnSuccess;
    }
    bool configure(const Panel &config) {
        gate=IOLockAlloc();
        if(!gate)return false;
        panel=config;
        panel.hardware->retain();
        panel.renderer->retain();
        return true;
    }
    bool start(IOService *controller) override {
        if(controller!=panel.hardware || !gate || !IOService::start(controller))return false;
        IOService *idle=nullptr;
        if(!__atomic_compare_exchange_n(&publisher,&idle,static_cast<IOService *>(this),false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)){
            IOService::stop(controller);
            return false;
        }
        opened=controller->open(this);
        auto *d=opened?controller->getDeviceMemoryWithIndex(0):nullptr;
        auto *ranges=OSArray::withCapacity(1);
        bool valid=d && ranges && ranges->setObject(d) && !controller->isInactive() &&
            !panel.renderer->isInactive() && d->getLength()==panel.mode.bytes;
        if(valid){
            range=d;
            setDeviceMemory(ranges);
            valid=getDeviceMemoryWithIndex(0)==range;
        }
        OSSafeReleaseNULL(ranges);
        auto *root=IOService::getResourceService();
        if(valid && root && !root->getProperty(plrdisplayowner::resource)){
            IOService::publishResource(plrdisplayowner::resource,this);
            if(root->getProperty(plrdisplayowner::resource)==this){
                registerService();
                return true;
            }
        }
        unpublish();
        if(opened)controller->close(this);
        opened=false;
        IOService::stop(controller);
        return false;
    }
    IOReturn update(IOService *renderer,OSObject *surface,uint64_t seq,bool cancel) {
        if(!surface || !seq || renderer!=panel.renderer || !surface->metaCast("IOSurface"))
            return kIOReturnBadArgument;
        if(!cancel && !live())return kIOReturnNotReady;
        IOLockLock(gate);
        IOReturn status=kIOReturnNotReady;
        Ticket cancelled{};
        unsigned i=0;
        while(i<count && queue[i].image!=surface)i++;
        if(cancel) {
            if(i<count && queue[i].number==seq) {
                if(queue[i].reading)status=kIOReturnBusy;
                else {cancelled=remove(i);status=kIOReturnSuccess;}
            }
        } else if(i<count || count==8)status=kIOReturnBusy;
        else if(seq<=latest)status=kIOReturnBadArgument;
        else if(__atomic_load_n(&pinned,__ATOMIC_ACQUIRE)) {
            surface->retain();
            queue[count++]={surface,seq,false};
            latest=seq;
            status=kIOReturnSuccess;
        }
        IOLockUnlock(gate);
        if(cancelled.image)deliver(cancelled,kIOReturnNotReady);
        return status;
    }
    void stop(IOService *controller) override {
        unpublish();
        if(opened){controller->close(this);opened=false;}
        IOService::stop(controller);
    }
    void free() override {
        if(gate)IOLockFree(gate);
        OSSafeReleaseNULL(panel.renderer);
        OSSafeReleaseNULL(panel.hardware);
        IOService::free();
    }
};
OSDefineMetaClassAndStructors(PlrGopPublisher,IOService)
namespace plrdisplayowner {
IOReturn publishPanel(const Panel &panel,IOService **result) {
    if(!result)return kIOReturnBadArgument;
    *result=nullptr;
    unsigned enabled=0;
    if(!PE_parse_boot_argn("plr-gop-owner",&enabled,sizeof(enabled)) || enabled!=1)
        return kIOReturnUnsupported;
    if(!panel.hardware || !panel.renderer || !panel.pin || !panel.running || !panel.unpin ||
       !panel.consumed || !panel.prepare || !panel.refresh || panel.hardware->isInactive() || panel.renderer->isInactive() ||
       panel.mode.pixelFormat!=plrpanel::bgra || !plrdisplay::layoutFor(panel.mode.width,panel.mode.height) ||
       !plrdisplay::valid({panel.mode.physical,panel.mode.bytes,panel.mode.stride,panel.mode.width,panel.mode.height},
                            panel.mode.width,panel.mode.height))return kIOReturnBadArgument;
    auto *p=new PlrGopPublisher;
    if(!p)return kIOReturnNoMemory;
    if(!p->init() || !p->configure(panel) || !p->attach(panel.hardware)){
        p->release();
        return kIOReturnNoResources;
    }
    if(!p->start(panel.hardware)){
        p->detach(panel.hardware);
        p->release();
        return kIOReturnNotReady;
    }
    *result=p;
    return kIOReturnSuccess;
}
IOReturn offerFrame(IOService *p,IOService *renderer,OSObject *image,uint64_t sequence) {
    auto *source=OSDynamicCast(PlrGopPublisher,p);
    return source?source->update(renderer,image,sequence,false):kIOReturnBadArgument;
}
IOReturn cancelFrame(IOService *p,IOService *renderer,OSObject *image,uint64_t sequence) {
    auto *source=OSDynamicCast(PlrGopPublisher,p);
    return source?source->update(renderer,image,sequence,true):kIOReturnBadArgument;
}
}
