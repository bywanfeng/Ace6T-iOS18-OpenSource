// SPDX-License-Identifier: BSD-2-Clause-Patent
// Dedicated PLR110 digitizer (Report 3, with 22G100 FromEdgeTip wrapper) and
// Consumer Control button device (Report 2: Home, Power, Volume +/-).
#include <IOKit/IOLib.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSIterator.h>
#if __has_feature(ptrauth_calls)
#include <ptrauth.h>
#endif
#include "PlrTouchDevice.hpp"
#include "TouchDescriptor.inc"
extern "C" void plr_hid_accepted(unsigned);
extern "C" void plr_ui_activity(void);
#if TARGET_OS_OSX || !TARGET_OS_IOS
#error iOS ABI required
#endif
#include <arm64/proc_reg.h>
static_assert(ARM_PGBYTES==4096, "4 KiB ARM granule required");

namespace {
// Consumer Control collection (Report ID 2): bit 0 Menu/Home, bit 1 Power,
// bit 2 Volume Increment, bit 3 Volume Decrement. Kept on its own IOHIDDevice
// so the digitizer keeps Digitizer/Touch Screen as its primary collection.
static const unsigned char buttonDescriptor[] = {
    0x05,0x0c,0x09,0x01,0xa1,0x01,0x85,0x02,
    0x09,0x40,0x09,0x30,0x09,0xe9,0x09,0xea,
    0x15,0x00,0x25,0x01,0x75,0x01,0x95,0x04,0x81,0x02,
    0x75,0x04,0x95,0x01,0x81,0x03,0xc0
};

struct Notification {
    unsigned count;
    const uint16_t *xs;
    const uint16_t *ys;
    const uint8_t *ids;
    bool accepted = false;
};

IOLock *registry=nullptr;
IOLock *ensureLock() {
    IOLock *p=__atomic_load_n(&registry,__ATOMIC_ACQUIRE);
    if (p) return p;
    IOLock *candidate=IOLockAlloc();
    if (!candidate) return nullptr;
    if (__atomic_compare_exchange_n(&registry,&p,candidate,false,__ATOMIC_RELEASE,__ATOMIC_ACQUIRE))
        return candidate;
    IOLockFree(candidate);
    return p;
}

// Wrap IOHIDEventDriver::dispatchEvent ONLY for PlrTouchDevice's own driver
// instance so contacts starting near a screen edge carry
// kIOHIDDigitizerEventFromEdgeTip (0x800). Without this bit, UIKit derives
// edgeType=0 and SpringBoard's home-bar swipe recognizer fails immediately.
// All 220 slot discriminators, dispatchEvent (slot 198, div 0x1134), and
// IOHIDEvent slots 18/23/24/25 + _children (+0x18) were verified directly
// against 22G100 D74AP kernelcache.decompressed (0 diffs vs 24A446).
namespace edge {
PlrEdgeDiag diag{};
#if !__has_feature(ptrauth_calls)
static void install(IORegistryEntry *) {}
#else
enum {kSlots=256,kDispatch=198,kGetType=18,kGetInteger=23,kSetInteger=24,kGetFixed=25,kContacts=256};
enum : uint32_t {kDigitizer=11,kX=0xB0000,kY=0xB0001,kIndex=0xB0005,kMask=0xB0007,kTouch=0xB0009,kMaskTouch=2,kFromEdgeTip=0x800};
enum : uint16_t {kDivDispatch=0x1134,kDivGetType=0x8758,kDivGetInteger=0x02c5,kDivSetInteger=0x130e,kDivGetFixed=0xf637,kVptrDiscriminator=0xcda1};
// PLR110 1272x2800 (~450 ppi): ~3 mm left/right (~54 px), ~3.6 mm top (~64 px),
// ~7.2 mm bottom (~128 px) to catch natural thumb swipes from the Home bar.
static const int32_t kEdgeX=54*65536/1272,kEdgeTopY=64*65536/2800,kEdgeBottomY=128*65536/2800;
static void (*originalDispatch)(IOService *,OSObject *,IOOptionBits);
static void **wrappedTable;
static bool fromEdge[kContacts];

static const uint16_t kSlotDiversity[]={
    0x3771,0x56b7,0xbaa2,0x3607,0x2e4a,0x3a87,0x89a9,0xfffc,0xfc74,0x5635,0xbe60,0x32e5,
    0x9209,0x4a6a,0xedc5,0x5c68,0x6a10,0x7a2a,0xaf75,0x137e,0x0655,0x43aa,0x12e9,0x4578,
    0x4275,0xff53,0x1814,0x122e,0x13f6,0x1d35,0xacb1,0x7eb0,0x1262,0x82eb,0x164e,0x37a5,
    0xb659,0x6c51,0xa20f,0xb3b6,0x6bcb,0x5a20,0x5062,0x00d7,0x7c85,0x8a26,0x3539,0x688b,
    0x1e60,0x1955,0x0689,0xc256,0xa383,0xf021,0x1f0a,0xb4bb,0x8ffc,0xb5b9,0x8764,0x5d96,
    0x80d9,0x0c9c,0x5d0a,0xcbcc,0x617d,0x848a,0x2312,0x3540,0xc257,0x3025,0x9fc2,0x5038,
    0xc666,0x6cc3,0x550c,0xa19a,0xa51b,0x4577,0x573c,0x1a4e,0x6c3d,0xb049,0xc4b2,0xc90d,
    0x7d59,0x4897,0x3c68,0xb085,0x4529,0x639f,0xccfb,0x55eb,0xe933,0xaec3,0x5ec5,0x5219,
    0xc6b2,0x8a43,0x4a20,0xd9f2,0x981a,0xa27f,0xc4f9,0x6b87,0x60a1,0x7e78,0x36aa,0x86ef,
    0x9be9,0x7318,0x93b7,0x638e,0x61a6,0x9175,0x136b,0xdb58,0x4a31,0x0988,0x5393,0xabe0,
    0x0ad9,0x6c99,0xd52d,0xe213,0x308f,0xd78d,0x3a1d,0xa390,0x240b,0x1b89,0x8d3c,0x2652,
    0x7f14,0x0759,0x63c4,0x800f,0x9cc2,0x02ac,0x785f,0xcc6b,0x82cd,0x808e,0x37ce,0xa4c7,
    0xe8de,0xa343,0x4bc0,0xf8a6,0xac7f,0x7974,0xea1b,0x4b35,0x9eb4,0x595a,0x5b2b,0x699e,
    0x2b52,0xf40e,0x0ddb,0x0f88,0x8700,0x36c3,0x058e,0xf16e,0x3a71,0xda1e,0x10b6,0x8654,
    0x96c3,0x4cb5,0x19b8,0x6518,0x5717,0xd2bf,0x09fa,0xad91,0xd335,0x4902,0xae57,0xaad9,
    0x5299,0xe604,0x8660,0x0189,0xc3de,0x41f6,0x5c1e,0xb54e,0xef25,0x4bdd,0xefa8,0x9835,
    0xae71,0x67cf,0xa85e,0x7b4f,0x4abb,0xc0d0,0x1134,0x7eca,0xf128,0xc748,0xa49a,0xde1d,
    0x90ba,0xea29,0xce88,0xc62d,0x0078,0x0dce,0x454b,0xc58b,0xe23b,0x2684,0xcca1,0xfe11,
    0x69fc,0xaaca,0x6518,0x7547,
};
static constexpr unsigned kDriverSlots=sizeof(kSlotDiversity)/sizeof(kSlotDiversity[0]);
static_assert(kDriverSlots>kDispatch && kDriverSlots<=kSlots,"dispatch slot in range");

static void **vtableOf(void *object) {
    return reinterpret_cast<void **>(ptrauth_auth_data(*reinterpret_cast<void **>(object),
        ptrauth_key_process_independent_data,
        ptrauth_blend_discriminator(object,kVptrDiscriminator)));
}
template <typename R,typename... A> static R call(void *object,unsigned slot,uint16_t diversity,A... args) {
    void **entry=vtableOf(object)+slot;
    void *function=ptrauth_auth_and_resign(*entry,ptrauth_key_function_pointer,
        ptrauth_blend_discriminator(entry,diversity),ptrauth_key_function_pointer,0);
    return reinterpret_cast<R (*)(void *,A...)>(function)(object,args...);
}
static bool mark(void *child) {
    if(call<uint32_t,IOOptionBits>(child,kGetType,kDivGetType,0)!=kDigitizer)return false;
    const uint32_t index=(uint32_t)call<int32_t,uint32_t,IOOptionBits>(child,kGetInteger,kDivGetInteger,kIndex,0);
    if(index>=kContacts) {++diag.skipped;return false;}
    const uint32_t mask=(uint32_t)call<int32_t,uint32_t,IOOptionBits>(child,kGetInteger,kDivGetInteger,kMask,0);
    const bool touch=call<int32_t,uint32_t,IOOptionBits>(child,kGetInteger,kDivGetInteger,kTouch,0)!=0;
    if((mask&kMaskTouch) && touch) {
        const int32_t x=call<int32_t,uint32_t,IOOptionBits>(child,kGetFixed,kDivGetFixed,kX,0);
        const int32_t y=call<int32_t,uint32_t,IOOptionBits>(child,kGetFixed,kDivGetFixed,kY,0);
        const bool edged=x<kEdgeX || x>65536-kEdgeX || y<kEdgeTopY || y>65536-kEdgeBottomY;
        fromEdge[index]=edged;
        ++diag.begun;
        if(edged)++diag.edgeHits;
        diag.lastIdx=index;
        diag.lastX=x;
        diag.lastY=y;
        diag.lastMask=mask;
        diag.lastEdge=unsigned(edged);
    }
    const bool edged=fromEdge[index];
    if(edged)call<void,uint32_t,int32_t,IOOptionBits>(child,kSetInteger,kDivSetInteger,kMask,(int32_t)(mask|kFromEdgeTip),0);
    if(!touch && (mask&kMaskTouch))fromEdge[index]=false;
    return edged;
}
static void dispatch(IOService *self,OSObject *event,IOOptionBits options) {
    ++diag.dispatchCalls;
    if(event && call<uint32_t,IOOptionBits>(event,kGetType,kDivGetType,0)==kDigitizer) {
        OSArray *children=*reinterpret_cast<OSArray **>(reinterpret_cast<uint8_t *>(event)+24);
        if(children && OSDynamicCast(OSArray,children) && children->getCount()) {
            bool any=false;
            for(unsigned i=0;i<children->getCount();++i) {
                OSObject *child=children->getObject(i);
                if(child && child->metaCast("IOHIDEvent"))any|=mark(child);
                else ++diag.skipped;
            }
            if(any) {
                const uint32_t mask=(uint32_t)call<int32_t,uint32_t,IOOptionBits>(event,kGetInteger,kDivGetInteger,kMask,0);
                call<void,uint32_t,int32_t,IOOptionBits>(event,kSetInteger,kDivSetInteger,kMask,(int32_t)(mask|kFromEdgeTip),0);
            }
        } else if(!children) mark(event);
    }
    originalDispatch(self,event,options);
}
static void install(IORegistryEntry *driver) {
    if(!driver || kSlotDiversity[kDispatch]!=kDivDispatch)return;
    void **table=vtableOf(driver);
    if(originalDispatch) {
        if(table==wrappedTable)return;
        // Reuse not safe for a different class/vtable instance.
        return;
    }
    const OSMetaClass *meta=driver->getMetaClass();
    const char *name=meta?meta->getClassName():nullptr;
    if(!name || strcmp(name,"IOHIDEventDriver")) {diag.installStatus=1;return;}
    void **copy=static_cast<void **>(IOMalloc(kDriverSlots*sizeof(void *)));
    if(!copy)return;
    unsigned copied=0;
    diag.badSlot=kSlots;
    for(unsigned i=0;i<kDriverSlots;++i) {
        void *entry=table[i];
        void *function=entry?ptrauth_strip(entry,ptrauth_key_function_pointer):nullptr;
        if(!entry || ptrauth_sign_unauthenticated(function,ptrauth_key_function_pointer,
               ptrauth_blend_discriminator(&table[i],kSlotDiversity[i]))!=entry) {
            diag.badSlot=i;copied=0;break;
        }
        if(i==kDispatch) {
            originalDispatch=reinterpret_cast<void (*)(IOService *,OSObject *,IOOptionBits)>(
                ptrauth_sign_unauthenticated(function,ptrauth_key_function_pointer,0));
            function=ptrauth_strip(reinterpret_cast<void *>(&dispatch),ptrauth_key_function_pointer);
        }
        copy[i]=ptrauth_sign_unauthenticated(function,ptrauth_key_function_pointer,
            ptrauth_blend_discriminator(&copy[i],kSlotDiversity[i]));
        copied=i+1;
    }
    diag.copiedSlots=copied;
    if(copied!=kDriverSlots || !originalDispatch) {
        diag.installStatus=2;originalDispatch=nullptr;IOFree(copy,kDriverSlots*sizeof(void *));return;
    }
    wrappedTable=copy;
    diag.installStatus=3;
    __asm__ volatile("dmb ish":::"memory");
    *reinterpret_cast<void **>(driver)=ptrauth_sign_unauthenticated(copy,
        ptrauth_key_process_independent_data,
        ptrauth_blend_discriminator(driver,kVptrDiscriminator));
    IOLog("PLR S3910 edge wrapper installed slots=%u edge=%d/%d/%d\n",copied,kEdgeX,kEdgeTopY,kEdgeBottomY);
}
#endif
} // namespace edge
}

class PlrTouchDevice;
static PlrTouchDevice *current=nullptr;
class PlrTouchDevice final : public IOHIDDevice {
    OSDeclareDefaultStructors(PlrTouchDevice)
    IOWorkLoop *loop=nullptr;
    plrtouch::Layout layout{};
    plrtouch::Route route{};
    bool online=false, armed=false;
    unsigned logged=0;
    IOTimerEventSource *timer=nullptr;
    plrtouch::ReleaseTimer retry{};
    void reconcileTimer() {
        if (!online || !timer) return;
        auto delay=retry.delayMS(route);
        if (!delay) {
            if(armed) timer->cancelTimeout();
            armed=false;
        } else if(!armed) {
            armed=timer->setTimeoutMS(delay)==kIOReturnSuccess;
            if(!armed) IOLog("PLR110 touch release timer unavailable\n");
        }
    }
    static void retryRelease(OSObject *owner,IOTimerEventSource *source) {
        auto *self=OSDynamicCast(PlrTouchDevice,owner);
        if(!self || !self->online || self->timer!=source || !self->armed) return;
        self->armed=false;
        auto result=self->retry.fire(self->route);
        if(result.output && !self->retry.delayMS(self->route))
            IOLog("PLR110 touch release retry budget exhausted\n");
        self->reconcileTimer();
    }
    void detachTimer() {
        if(!timer) return;
        timer->cancelTimeout();
        loop->removeEventSource(timer);
        OSSafeReleaseNULL(timer);
    }
    static bool integrated(IORegistryEntry *e) {
        return e->setProperty("Built-In",true) &&
               e->setProperty("DisplayIntegrated",true) &&
               e->setProperty("PrimaryUsagePage",13ULL,32) &&
               e->setProperty("PrimaryUsage",4ULL,32);
    }
    friend bool plr_touch_publish_display(IOService *);
    static bool hasConsumer(IORegistryEntry *from,unsigned depth,bool publish=false) {
        if(!depth) return false;
        OSIterator *it=from->getChildIterator(gIOServicePlane);
        if(!it) return false;
        bool found=false;
        while(OSObject *object=it->getNextObject()) {
            IORegistryEntry *child=OSDynamicCast(IORegistryEntry,object);
            if(!child) continue;
            if(child->metaCast("IOHIDEventDriver")) {
                edge::install(child);
                found=!publish || (from->metaCast("IOHIDInterface") && integrated(from) && integrated(child));
            } else found=hasConsumer(child,depth-1,publish);
            if(found) break;
        }
        it->release();
        return found;
    }
    // Accessed exclusively inside the device workloop gate, including retry
    // and drain. Cache only a positive lookup for this gesture. The registry
    // owns all objects: no child pointer or retain survives the iterator.
    SInt32 consumerGeneration=0;
    bool consumerKnown=false;
    bool consumerReady() {
        const SInt32 generation=IORegistryEntry::getGenerationCount();
        if(consumerKnown && route.held() && generation==consumerGeneration)return true;
        consumerKnown=false;
        if(!hasConsumer(this,4))return false;
        consumerGeneration=generation;
        consumerKnown=generation==IORegistryEntry::getGenerationCount();
        return true;
    }
    static int send(void *context,const uint8_t *bytes,size_t count) {
        auto *self=static_cast<PlrTouchDevice *>(context);
        if(!self->online || !self->consumerReady()) return kIOReturnNotReady;
        auto *buffer=IOBufferMemoryDescriptor::withBytes(bytes,count,kIODirectionNone);
        if(!buffer) {self->consumerKnown=false;return kIOReturnNoMemory;}
        IOReturn result=self->handleReport(buffer,kIOHIDReportTypeInput,0);
        buffer->release();
        if(result!=kIOReturnSuccess)self->consumerKnown=false;
        return result;
    }
    static IOReturn process(OSObject *owner,void *arg,void *,void *,void *) {
        auto *self=OSDynamicCast(PlrTouchDevice,owner);
        if(!self || !self->online) return kIOReturnNotReady;
        auto &n=*static_cast<Notification *>(arg);
        const bool held=self->route.held()!=0;
        const auto result=self->route.publish(n.count,n.xs,n.ys,n.ids);
        // Exclude unchanged polls, invalid inputs and failed HID submissions.
        if(result.sent && result.accepted()) {
            n.accepted=true;
            plr_hid_accepted(n.count ? (held ? 2u : 1u) : 3u);
            plr_ui_activity();
        }
        self->reconcileTimer();
        unsigned flag=result.output?8u:n.count>1?4u:n.count?1u:2u;
        if(result.sent && !(self->logged&flag)){
            if(result.output)IOLog("PLR S3910 first HID reject=%x\n",unsigned(result.output));
            else IOLog("PLR S3910 first HID report contacts=%u\n",n.count);
            self->logged|=flag;
        }
        if(result.output) return result.output;
        return result.input<0 ? kIOReturnBadArgument : kIOReturnSuccess;
    }
    static IOReturn snapshotAction(OSObject *owner,void *out,void *,void *,void *) {
        auto *self=OSDynamicCast(PlrTouchDevice,owner);
        if(!self || !self->online) return kIOReturnNotReady;
        *static_cast<plrtouch::Stats *>(out)=self->route.stats();
        return kIOReturnSuccess;
    }
    static IOReturn drain(OSObject *owner,void *,void *,void *,void *) {
        auto *self=OSDynamicCast(PlrTouchDevice,owner);
        if(!self) return kIOReturnBadArgument;
        if(self->timer) self->timer->cancelTimeout();
        self->armed=false;
        self->consumerKnown=false;
        int status=self->route.close().output;
        self->consumerKnown=false;
        self->online=false;
        return status;
    }
public:
    void configure(plrtouch::Layout l){layout=l;}
    IOWorkLoop *getWorkLoop() const override {return loop;}
    OSString *newTransportString() const override {return OSString::withCString("SPI");}
    OSString *newProductString() const override {return OSString::withCString("PLR110 Touch Screen");}
    IOReturn newReportDescriptor(IOMemoryDescriptor **out) const override {
        if(!out) return kIOReturnBadArgument;
        *out=IOBufferMemoryDescriptor::withBytes(touchDescriptor,sizeof(touchDescriptor),kIODirectionNone);
        return *out ? kIOReturnSuccess : kIOReturnNoMemory;
    }
    bool start(IOService *parent) override {
        IOLock *guard=ensureLock();
        if(!guard || !parent || !layout.valid() || loop) return false;
        loop=IOWorkLoop::workLoop();
        if(!loop || !setProperty("HIDDefaultBehavior",true) || !setProperty("Built-In",true) ||
           !setProperty("DisplayIntegrated",true) || !setProperty("DigitizerCollectionDispatch",true) ||
           !setProperty("PrimaryUsagePage",13ULL,32) || !setProperty("PrimaryUsage",4ULL,32) ||
           !route.open(layout,{this,send}) || !IOHIDDevice::start(parent)) return false;
        timer=IOTimerEventSource::timerEventSource(this,retryRelease);
        if(!timer || loop->addEventSource(timer)!=kIOReturnSuccess) {
            OSSafeReleaseNULL(timer);
            IOHIDDevice::stop(parent);
            return false;
        }
        IOLockLock(guard);
        if(current) { IOLockUnlock(guard); detachTimer(); IOHIDDevice::stop(parent); return false; }
        online=true;
        retain();
        current=this;
        IOLockUnlock(guard);
        return true;
    }
    bool receive(Notification &n) {
        return loop && loop->runAction(process,this,&n)==kIOReturnSuccess;
    }
    bool snapshot(plrtouch::Stats *s) {
        return s && loop && loop->runAction(snapshotAction,this,s)==kIOReturnSuccess;
    }
    void stop(IOService *parent) override {
        auto *guard=__atomic_load_n(&registry,__ATOMIC_ACQUIRE);
        bool remove=false;
        if (guard) {
            IOLockLock(guard);
            if(current==this){current=nullptr;remove=true;}
            IOLockUnlock(guard);
        }
        if (loop && loop->runAction(drain,this)!=kIOReturnSuccess)
            IOLog("PLR110 touch release was not acknowledged at stop\n");
        detachTimer();
        IOHIDDevice::stop(parent);
        if(remove) release();
    }
    void free() override {
        OSSafeReleaseNULL(loop);
        IOHIDDevice::free();
    }
};
OSDefineMetaClassAndStructors(PlrTouchDevice,IOHIDDevice)

class PlrButtonDevice final : public IOHIDDevice {
    OSDeclareDefaultStructors(PlrButtonDevice)
    IOWorkLoop *loop=nullptr;
    bool online=false;
    static bool hasDriver(IORegistryEntry *from,unsigned depth) {
        if(!depth)return false;
        OSIterator *it=from->getChildIterator(gIOServicePlane);
        if(!it)return false;
        bool found=false;
        while(OSObject *obj=it->getNextObject()) {
            IORegistryEntry *child=OSDynamicCast(IORegistryEntry,obj);
            if(!child)continue;
            found=child->metaCast("IOHIDEventDriver") || hasDriver(child,depth-1);
            if(found)break;
        }
        it->release();
        return found;
    }
    static void buttonsNotify(void *owner,uint32_t mask) {
        auto *self=OSDynamicCast(PlrButtonDevice,static_cast<OSObject *>(owner));
        if(!self || !self->online)return;
        if(!hasDriver(self,4)) {
            IOLog("PLR button deferred mask=%#x\n",mask);
            return;
        }
        uint8_t report[2]={2,static_cast<uint8_t>(mask&0x0fu)};
        auto *buf=IOBufferMemoryDescriptor::withBytes(report,sizeof(report),kIODirectionNone);
        IOReturn rc=buf?self->handleReport(buf,kIOHIDReportTypeInput,0):kIOReturnNoMemory;
        OSSafeReleaseNULL(buf);
        IOLog("PLR button mask=%#x rc=%x\n",mask,unsigned(rc));
    }
public:
    IOWorkLoop *getWorkLoop() const override {return loop;}
    OSString *newTransportString() const override {return OSString::withCString("SPMI");}
    OSString *newProductString() const override {return OSString::withCString("PLR110 Hardware Buttons");}
    IOReturn newReportDescriptor(IOMemoryDescriptor **out) const override {
        if(!out)return kIOReturnBadArgument;
        *out=IOBufferMemoryDescriptor::withBytes(buttonDescriptor,sizeof(buttonDescriptor),kIODirectionNone);
        return *out?kIOReturnSuccess:kIOReturnNoMemory;
    }
    bool start(IOService *parent) override {
        if(!parent || loop)return false;
        loop=IOWorkLoop::workLoop();
        if(!loop || !setProperty("HIDDefaultBehavior",true) || !setProperty("Built-In",true) ||
           !IOHIDDevice::start(parent))return false;
        online=true;
        ace6t_buttons_start(this,loop,buttonsNotify);
        return true;
    }
    void stop(IOService *parent) override {
        online=false;
        if(loop)ace6t_buttons_stop(loop);
        IOHIDDevice::stop(parent);
    }
    void free() override {
        OSSafeReleaseNULL(loop);
        IOHIDDevice::free();
    }
};
OSDefineMetaClassAndStructors(PlrButtonDevice,IOHIDDevice)

bool plr_touch_publish_display(IOService *service) {
    auto *device=OSDynamicCast(PlrTouchDevice,service);
    return device && !device->isInactive() && PlrTouchDevice::hasConsumer(device,4,true);
}
IOService *plr_touch_allocate(const plrtouch::Layout &l) {
    if(!l.valid()) return nullptr;
    auto *d=new PlrTouchDevice;
    if(d) d->configure(l);
    return d;
}
IOService *plr_button_allocate(void) {
    return new PlrButtonDevice;
}
bool plr_touch_snapshot(IOService *service,plrtouch::Stats *out) {
    if(!service || !out) return false;
    auto *d=OSDynamicCast(PlrTouchDevice,service);
    return d && d->snapshot(out);
}
void plr_touch_edge_diag(PlrEdgeDiag *out) {
    if(out)*out=edge::diag;
}
static bool publishTouch(Notification &n) {
    auto *guard=__atomic_load_n(&registry,__ATOMIC_ACQUIRE);
    if(!guard) return false;
    IOLockLock(guard);
    auto *d=current;
    if(d)d->retain();
    IOLockUnlock(guard);
    if(!d)return false;
    bool result=d->receive(n);
    d->release();
    return result;
}
bool plr_touch_publish_contacts(const plrtouch::Contacts &c,bool &accepted) {
    Notification n{c.count,c.xs,c.ys,c.ids};
    const bool ok=publishTouch(n);
    accepted=ok && n.accepted;
    return ok;
}
extern "C" bool ace6t_publish_physical_touch(unsigned count,const uint16_t *xs,
                                             const uint16_t *ys,const uint8_t *ids) {
    Notification n{count,xs,ys,ids};
    return publishTouch(n);
}
