// SPDX-License-Identifier: BSD-2-Clause-Patent
// A digitizer-only device. No synthetic inputs, boot arguments, hardware
// mappings, kernel modifications or automatic service registration.
#include <IOKit/IOLib.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSIterator.h>
#include "PlrTouchDevice.hpp"
#include "TouchDescriptor.inc"
#if TARGET_OS_OSX || !TARGET_OS_IOS
#error iOS ABI required
#endif
#include <arm64/proc_reg.h>
static_assert(ARM_PGBYTES==4096, "4 KiB ARM granule required");
namespace {
struct Notification {
    unsigned count;
    const uint16_t *xs;
    const uint16_t *ys;
    const uint8_t *ids;
};
// Existing Ace6tTouchDma's callback has no context parameter. A single
// registration is guarded by a lifetime lock and a retained device reference.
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
    // Called under the same work-loop gate as the physical callback.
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
    // Both the Ace6T port and Coachz mark the matched event service and
    // interface as the built-in touch screen, not just the IOHIDDevice.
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
            if(child->metaCast("IOHIDEventDriver"))
                found=!publish || (from->metaCast("IOHIDInterface") && integrated(from) && integrated(child));
            else found=hasConsumer(child,depth-1,publish);
            if(found) break;
        }
        it->release();
        return found;
    }
    static int send(void *context,const uint8_t *bytes,size_t count) {
        auto *self=static_cast<PlrTouchDevice *>(context);
        if(!self->online || !hasConsumer(self,4)) return kIOReturnNotReady;
        auto *buffer=IOBufferMemoryDescriptor::withBytes(bytes,count,kIODirectionNone);
        if(!buffer) return kIOReturnNoMemory;
        IOReturn result=self->handleReport(buffer,kIOHIDReportTypeInput,0);
        buffer->release();
        return result;
    }
    static IOReturn process(OSObject *owner,void *arg,void *,void *,void *) {
        auto *self=OSDynamicCast(PlrTouchDevice,owner);
        if(!self || !self->online) return kIOReturnNotReady;
        const auto &n=*static_cast<Notification *>(arg);
        const auto result=self->route.publish(n.count,n.xs,n.ys,n.ids);
        self->reconcileTimer();
        // Route::publish also succeeds on duplicate frames. Only count a
        // submission that actually reached handleReport and returned success.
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
        int status=self->route.close().output;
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
bool plr_touch_snapshot(IOService *service,plrtouch::Stats *out) {
    if(!service || !out) return false;
    auto *d=OSDynamicCast(PlrTouchDevice,service);
    return d && d->snapshot(out);
}
extern "C" bool ace6t_publish_physical_touch(unsigned count,const uint16_t *xs,
                                             const uint16_t *ys,const uint8_t *ids) {
    auto *guard=__atomic_load_n(&registry,__ATOMIC_ACQUIRE);
    if(!guard) return false;
    IOLockLock(guard);
    auto *d=current;
    if(d)d->retain();
    IOLockUnlock(guard);
    if(!d)return false;
    Notification n{count,xs,ys,ids};
    bool result=d->receive(n);
    d->release();
    return result;
}
