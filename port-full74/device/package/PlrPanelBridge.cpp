// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrPanelBridge.hpp"
#include "PlrDisplay.hpp"
#include <IOKit/IOLib.h>
#include <libkern/c++/OSArray.h>
#include <pexpert/pexpert.h>
#include <pexpert/arm64/boot.h>
#include <kern/task.h>

bool plrbridge::observe(Geometry &out) {
    out={};
    PE_Video v{};
    const auto *boot=static_cast<const boot_args *>(PE_state.bootArgs);
    if(!boot || PE_current_console(&v) || v.v_display!=1 || v.v_rotate || v.v_depth!=32 ||
       !plrdisplay::layoutFor(v.v_width,v.v_height) || v.v_rowBytes>65536 ||
       boot->Video.v_display!=1 || boot->Video.v_depth!=32 ||
       v.v_baseAddr!=boot->Video.v_baseAddr || v.v_rowBytes!=boot->Video.v_rowBytes ||
       v.v_width!=boot->Video.v_width || v.v_height!=boot->Video.v_height)return false;
    const auto w=uint32_t(v.v_width),h=uint32_t(v.v_height);
    const uint64_t bytes=uint64_t(v.v_rowBytes)*h;
    if(!plrdisplay::valid({v.v_baseAddr,bytes,v.v_rowBytes,w,h},w,h))return false;
    out={v.v_baseAddr,bytes,v.v_rowBytes,w,h};
    return true;
}

class PlrPanelBridge final : public IOService {
    OSDeclareDefaultStructors(PlrPanelBridge)
    plrbridge::Backend backend{};
    plrdisplayowner::Mode mode{};
    IODeviceMemory *range=nullptr;
    uint64_t generation=0,last=0;
    bool opened=false;
    unsigned reserved=0,claimed=0,failed=0;

    bool current() {
        auto *hw=backend.hardware;
        return __atomic_load_n(&reserved,__ATOMIC_ACQUIRE) && !isInactive() &&
            !__atomic_load_n(&failed,__ATOMIC_ACQUIRE) && !hw->isInactive() &&
            !backend.renderer->isInactive() && getProvider()==hw && hw->isOpen(this) &&
            hw->getDeviceMemoryWithIndex(0)==range && getDeviceMemoryWithIndex(0)==range &&
            backend.active(hw,this,generation) && plrdisplayowner::consoleMatches(mode);
    }
    void releaseLease() {
        if(__atomic_exchange_n(&reserved,0u,__ATOMIC_ACQ_REL))
            backend.release(backend.hardware,this,generation);
    }
    void closeHardware() {
        releaseLease();
        if(opened){backend.hardware->close(this);opened=false;}
    }
    bool clientOK(IOService *client,uint64_t gen) {
        return client && gen && gen==generation && client->getProvider()==this &&
            !client->isInactive() && isOpen(client) && current();
    }
    static bool pin(IOService *obj,IOService *client,uint64_t gen) {
        auto *s=OSDynamicCast(PlrPanelBridge,obj);
        unsigned idle=0;
        return s && s->clientOK(client,gen) &&
            __atomic_compare_exchange_n(&s->claimed,&idle,1u,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    }
    static bool running(IOService *obj,IOService *client,uint64_t gen) {
        auto *s=OSDynamicCast(PlrPanelBridge,obj);
        return s && __atomic_load_n(&s->claimed,__ATOMIC_ACQUIRE) && s->clientOK(client,gen);
    }
    static void unpin(IOService *obj,IOService *client,uint64_t gen) {
        auto *s=OSDynamicCast(PlrPanelBridge,obj);
        if(s && gen==s->generation && s->isOpen(client) &&
           __atomic_exchange_n(&s->claimed,0u,__ATOMIC_ACQ_REL))s->releaseLease();
    }
    static IOReturn present(IOService *obj,IOService *client,uint64_t gen,
                            IOMemoryMap *map,uint64_t ticket,uint64_t *ack) {
        if(!ack)return kIOReturnBadArgument;
        *ack=0;
        auto *s=OSDynamicCast(PlrPanelBridge,obj);
        if(!s || !ticket || !map || !running(obj,client,gen))return kIOReturnNotReady;
        const auto &m=s->mode;
        if(map->getMemoryDescriptor()!=s->range || map->getAddressTask()!=kernel_task ||
           map->getPhysicalAddress()!=m.physical || map->getLength()!=m.bytes ||
           !map->getVirtualAddress() || (map->getMapOptions()&kIOMapReadOnly) ||
           (map->getMapOptions()&kIOMapCacheMask)!=m.cache)return kIOReturnBadArgument;
        // The scanout gate serializes calls. Never infer success from a CPU
        // barrier, a TE edge, an elapsed frame interval or an old ticket.
        if(ticket<=s->last)return kIOReturnBadArgument;
        s->last=ticket;
        uint64_t returned=0;
        auto status=s->backend.present(s->backend.hardware,s,gen,map,ticket,&returned);
        if(status!=kIOReturnSuccess || returned!=ticket || !running(obj,client,gen)){
            __atomic_store_n(&s->failed,1u,__ATOMIC_RELEASE);
            return status==kIOReturnSuccess?kIOReturnNotReady:status;
        }
        *ack=returned;
        return kIOReturnSuccess;
    }
    bool handleOpen(IOService *client,IOOptionBits opts,void *arg) override {
        return client && !opts && !arg && !client->isInactive() && client->getProvider()==this &&
            client->metaCast("PlrLiveDisplay") && current() && IOService::handleOpen(client,opts,arg);
    }
public:
    void configure(const plrbridge::Backend &b) {
        backend=b;
        b.hardware->retain();
        b.renderer->retain();
    }
    bool start(IOService *provider) override {
        if(provider!=backend.hardware || !IOService::start(provider))return false;
        opened=provider->open(this);
        if(opened && backend.reserve(provider,this,&mode,&generation)){
            __atomic_store_n(&reserved,1u,__ATOMIC_RELEASE);
            auto *d=provider->getDeviceMemoryWithIndex(0);
            IOByteCount span=0;
            if(generation && d && plrdisplayowner::consoleMatches(mode) &&
               d->getLength()==mode.bytes &&
               d->getPhysicalSegment(0,&span,kIOMemoryMapperNone)==mode.physical && span>=mode.bytes) {
                auto *ranges=OSArray::withCapacity(1);
                if(ranges && ranges->setObject(d)){
                    setDeviceMemory(ranges);
                    range=d;
                }
                OSSafeReleaseNULL(ranges);
                if(range && current()){
                    setName("NativeGOPFramebuffer");
                    registerService();
                    return true;
                }
            }
        }
        closeHardware();
        IOService::stop(provider);
        return false;
    }
    using IOService::callPlatformFunction;
    IOReturn callPlatformFunction(const char *key,bool wait,void *a,void *b,void *c,void *d) override {
        if(!key)return kIOReturnBadArgument;
        if(strcmp(key,plrlive::copyGrant))
            return IOService::callPlatformFunction(key,wait,a,b,c,d);
        auto *client=static_cast<IOService *>(a);
        if(wait || !a || !b || c || d || !isOpen(client) ||
           !clientOK(client,generation))return kIOReturnNotPermitted;
        *static_cast<plrlive::Grant *>(b)={this,backend.renderer,mode,generation,
            pin,running,unpin,backend.read,backend.done,present};
        return kIOReturnSuccess;
    }
    void stop(IOService *provider) override {
        closeHardware();
        IOService::stop(provider);
    }
    void free() override {
        OSSafeReleaseNULL(backend.renderer);
        OSSafeReleaseNULL(backend.hardware);
        IOService::free();
    }
};
OSDefineMetaClassAndStructors(PlrPanelBridge,IOService)

IOReturn plrbridge::publish(const Backend &b,IOService **out) {
    if(!out)return kIOReturnBadArgument;
    *out=nullptr;
    unsigned enabled=0;
    if(!PE_parse_boot_argn("plr-gop-owner",&enabled,sizeof(enabled)) || enabled!=1)
        return kIOReturnUnsupported;
    if(!b.hardware || !b.renderer || !b.reserve || !b.active || !b.release ||
       !b.read || !b.done || !b.present)return kIOReturnBadArgument;
    Geometry v{};
    if(!observe(v) || b.hardware->isInactive() || b.renderer->isInactive())return kIOReturnNotReady;
    auto *node=new PlrPanelBridge;
    if(!node)return kIOReturnNoMemory;
    if(!node->init()){node->release();return kIOReturnNoResources;}
    node->configure(b);
    if(!node->attach(b.hardware)){node->release();return kIOReturnNoResources;}
    if(!node->start(b.hardware)){
        node->detach(b.hardware);
        node->release();
        return kIOReturnNotReady;
    }
    *out=node;
    return kIOReturnSuccess;
}
