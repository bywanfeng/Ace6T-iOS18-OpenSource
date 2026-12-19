// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <IOKit/IOLib.h>
#include <libkern/c++/OSSymbol.h>
#include "PlrCallers.hpp"
#include "PlrSpiProvider.hpp"
#include "PlrSpiDomain.h"

namespace {
// Address comparison only. These are the two hardware identities in the
// active HBP chain. No address in this file is converted into a mapping.
bool extent(IODeviceMemory *memory, uint64_t address, uint64_t bytes) {
    if (!memory || memory->getLength() != bytes) return false;
    IOByteCount n = 0;
    return memory->getPhysicalSegment(0,&n,kIOMemoryMapperNone)==address && n>=bytes;
}
IOService *publisher;
}

class PlrSpiProvider final : public IOService {
    OSDeclareDefaultStructors(PlrSpiProvider)
    enum : unsigned { Cold, Publishing, Ready, Acquiring, Active, Releasing, Spent };
    unsigned state = Cold;
    unsigned stopping = 0;
    IOService *nub = nullptr;
    plrhbp::Grant grant{};
    plrgpi::Link link{};
    bool useGpi=false,useSeDma=false;
    void finishGrant() {
        if(useGpi && !plrgpi::drain(link)) {
            // The owner and provider stay alive until cold reset. No new
            // transfers, no remapping, no release on an uncertain stop.
            retain();
            return;
        }
        grant.end(grant.resources);
        grant.resources->close(this);
    }
    unsigned phase() const {return __atomic_load_n(&state,__ATOMIC_ACQUIRE);}
    void phase(unsigned value) {__atomic_store_n(&state,value,__ATOMIC_RELEASE);}
    bool enter(unsigned from,unsigned to) {
        return __atomic_compare_exchange_n(&state,&from,to,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    }
    bool online() {
        return !__atomic_load_n(&stopping,__ATOMIC_ACQUIRE) && !isInactive() &&
               nub && !nub->isInactive() && grant.resources && !grant.resources->isInactive();
    }
    void unpublish() {
        if (__atomic_load_n(&publisher,__ATOMIC_ACQUIRE) != this) return;
        IOService *resources = IOService::getResourceService();
        OSObject *value = resources ? resources->copyProperty(plrpanel::touchOwner) : nullptr;
        if (value==this) resources->removeProperty(plrpanel::touchOwner);
        OSSafeReleaseNULL(value);
        IOService *ours = this;
        __atomic_compare_exchange_n(&publisher,&ours,nullptr,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    }
    static bool acquireBus(OSObject *obj, geni_spi *destination, unsigned *hz, unsigned *source) {
        auto *self = OSDynamicCast(PlrSpiProvider,obj);
        if (!self || !destination || !hz || !source || !self->enter(Ready,Acquiring)) return false;
        auto &g = self->grant;
        // The transport, in the default match category, opens the exact nub
        // before calling us. The hardware resource service has its own lock.
        auto *transport = self->nub->copyClientWithCategory(gIODefaultMatchCategoryKey);
        bool consumer = transport && transport->metaCast("PlrTouchTransport") &&
                        !transport->isInactive() && self->nub->isOpen(transport);
        OSSafeReleaseNULL(transport);
        bool opened = consumer && self->online() && g.resources->open(self);
        unsigned clock=0, select=0;
        bool begun = opened && self->online() && g.begin(g.resources,self->nub,&clock,&select);
        if (begun && self->online() && clock && select<=7) {
            geni_spi s{};
            s.se=g.io;
            s.wrapper.ctx=g.wrapperRead.ctx;
            s.wrapper.rd=g.wrapperRead.rd;
            s.poll_only=1;
            s.poll_limit=20000;
            // The existing driver reads the engine and wrapper geometry.
            // Its write path remains under PlrTouchTransport's control.
            if (geni_spi_read_info(&s)==0 && s.info.protocol==GENI_PROTO_SPI &&
                s.info.if_disable!=UINT32_MAX && !(s.info.geni_status & GENI_STATUS_M_ACTIVE) &&
                s.info.qup_hw_version && s.info.qup_hw_version!=UINT32_MAX && self->online()) {
                self->useSeDma=plrhbp::isBoard(g.resources);
                self->useGpi=!self->useSeDma && s.info.fifo_disabled!=0;
                bool ok=false;
                if(self->useSeDma) {
                    ok=plrhbp::setupBoardDma(s);
                } else if(self->useGpi) {
                    plrgpi::Channel lane{};
                    ok=g.gpi && g.gpi(g.resources,&lane) && self->online() &&
                       plrgpi::configure(self->link,lane,clock,select);
                } else {
                    ok=s.info.tx_fifo_depth>=4 && s.info.fifo_width_bits==32;
                }
                if(ok && self->online()) {
                    *destination=s;
                    *hz=clock;
                    *source=select;
                    self->phase(Active);
                    return true;
                }
            }
        }
        if (begun) self->finishGrant();
        else if (opened) g.resources->close(self);
        self->phase(Spent);
        self->unpublish();
        return false;
    }
    static bool irq(OSObject *obj) {
        auto *self = OSDynamicCast(PlrSpiProvider,obj);
        return self && self->running() && self->grant.asserted(self->grant.resources);
    }
    static void releaseBus(OSObject *obj) {
        auto *self = OSDynamicCast(PlrSpiProvider,obj);
        if (!self || !self->enter(Active,Releasing)) return;
        self->finishGrant();
        self->phase(Spent);
        self->unpublish();
    }
public:
    bool running() {return phase()==Active && online() &&
        (!useSeDma || plr_spi_domain_live()) && (!useGpi || plrgpi::available(link));}
    int packet(const uint8_t *tx,uint8_t *rx,size_t n) {
        return running() && useGpi ? plrgpi::packet(link,tx,rx,n) : GENI_ERR_IO;
    }
    IOReturn provide(const plrhbp::Grant &g) {
        if (!nub || !g.resources || g.resources==nub || g.resources==this ||
            g.resources->isInactive() || !g.io.rd || !g.io.wr || !g.io.delay_us ||
            !g.wrapperRead.rd || !g.begin || !g.end || !g.asserted ||
            nub->getDeviceMemoryWithIndex(0)!=g.engine || !extent(g.engine,0xa90000,0x4000) ||
            !extent(g.wrapper,0xac0000,0x2000)) return kIOReturnBadArgument;
        if (!enter(Cold,Publishing)) return kIOReturnBusy;
        IOService *registry = IOService::getResourceService();
        IOService *empty=nullptr;
        if (!registry || !__atomic_compare_exchange_n(&publisher,&empty,this,false,
                __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
            phase(Cold);
            return kIOReturnBusy;
        }
        OSObject *other = registry->copyProperty(plrpanel::touchOwner);
        if (other) {
            other->release();
            unpublish();
            phase(Cold);
            return kIOReturnBusy;
        }
        grant=g;
        grant.resources->retain();
        grant.engine->retain();
        grant.wrapper->retain();
        if (online()) IOService::publishResource(plrpanel::touchOwner,this);
        OSObject *entry = registry->copyProperty(plrpanel::touchOwner);
        bool visible = entry==this;
        OSSafeReleaseNULL(entry);
        if (!visible || !online()) {
            phase(Spent);
            unpublish();
            return kIOReturnNotReady;
        }
        phase(Ready);
        if (!online()) {
            unpublish();
            return kIOReturnNotReady;
        }
        return kIOReturnSuccess;
    }
    using IOService::callPlatformFunction;
    IOReturn callPlatformFunction(const OSSymbol *key, bool wait, void *a, void *b, void *c, void *d) override {
        if (!key || !key->isEqualTo(plrpanel::touchQuery))
            return IOService::callPlatformFunction(key,wait,a,b,c,d);
        if (!a || !b || !c || a!=nub || d || wait) return kIOReturnBadArgument;
        if (phase()!=Ready || !online()) return kIOReturnNotReady;
        auto *client=static_cast<IOService *>(b);
        if (client->isInactive() || client->getProvider()!=nub || !client->metaCast("PlrTouchTransport"))
            return kIOReturnNotPermitted;
        *static_cast<PlrTouchBus *>(c)={this,nub,acquireBus,irq,releaseBus};
        return kIOReturnSuccess;
    }
    bool start(IOService *parent) override {
        if (!parent || strcmp(parent->getName(),"plr-touch"))return false;
        if(!extent(parent->getDeviceMemoryWithIndex(0),0xa90000,0x4000)) {
            IOLog("PLR SPI4 nub missing engine range\n");
            return false;
        }
        if(!IOService::start(parent))return false;
        parent->retain();
        nub=parent;
        plrhbp::Grant g{};
        IOReturn rc=parent->callPlatformFunction(plrhbp::query,false,parent,this,&g,nullptr);
        if(rc==kIOReturnSuccess) {
            (void)provide(g);
        } else if(rc==kIOReturnUnsupported) {
            g={};
            if(plrhbp::copyBoardGrant(parent,g)) {
                IOReturn offered=provide(g);
                IOLog("PLR SPI4 board grant=%x\n",unsigned(offered));
                g.resources->release();
            }
        } else IOLog("PLR SPI4 owner query=%x\n",unsigned(rc));
        registerService();
        return true;
    }
    void stop(IOService *parent) override {
        __atomic_store_n(&stopping,1,__ATOMIC_RELEASE);
        // The transport holds a reference and releases any active lease.
        // Never dismantle the hardware under a running transaction.
        if (phase()!=Publishing) unpublish();
        IOService::stop(parent);
    }
    void free() override {
        OSSafeReleaseNULL(grant.wrapper);
        OSSafeReleaseNULL(grant.engine);
        OSSafeReleaseNULL(grant.resources);
        OSSafeReleaseNULL(nub);
        IOService::free();
    }
};
OSDefineMetaClassAndStructors(PlrSpiProvider, IOService)

IOReturn plrhbp::publish(IOService *nub, const Grant &g) {
    if (!nub || nub->isInactive()) return kIOReturnBadArgument;
    auto *key = OSSymbol::withCString(category);
    if (!key) return kIOReturnNoMemory;
    auto *client = nub->copyClientWithCategory(key);
    key->release();
    auto *provider = OSDynamicCast(PlrSpiProvider,client);
    IOReturn result = provider && provider->getProvider()==nub ? provider->provide(g) : kIOReturnNotReady;
    OSSafeReleaseNULL(client);
    return result;
}
int plrhbp::sendPacket(OSObject *owner,const uint8_t *tx,uint8_t *rx,size_t n) {
    auto *provider=OSDynamicCast(PlrSpiProvider,owner);
    return provider?provider->packet(tx,rx,n):GENI_ERR_IO;
}
bool plrhbp::running(OSObject *owner) {
    auto *provider=OSDynamicCast(PlrSpiProvider,owner);
    return provider && provider->running();
}
