// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrCallers.hpp"
#include "PlrSpiProvider.hpp"
#include "PlrSpiDomain.h"
#include "PlrDisplay.hpp"
#include "PlrTransaction.hpp"
#include "PlrInbox.hpp"
#include "PlrTouchDevice.hpp"
#include <IOKit/IOCatalogue.h>
#include <IOKit/IOLib.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSIterator.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSerialize.h>
#include <libkern/c++/OSUnserialize.h>
#include <kern/thread.h>
#include <kern/clock.h>
#include <kern/sched_prim.h>
extern "C" unsigned plr_last_hid(uint64_t cutoff,uint64_t *us);
#include <mach/kmod.h>
extern kmod_info_t g_kernel_kmod_info;
extern "C" unsigned plr_frame_progress(unsigned *);
extern "C" void plr_hid_init() __asm__("__GLOBAL__sub_I_PlrTouchDevice.cpp");

namespace {
PlrInbox<PlrTouchBus> pending;
unsigned registered;
// Read only this digitizer's event queue, after a real release. DebugState
// can be a serializer rather than a dictionary (Ace6tHomeInput). Missing
// fields use -1 so unavailable statistics cannot look like an empty queue.
static IOService *copyEventClient(IOService *parent,unsigned depth){
    if(!depth)return nullptr;
    auto *it=parent->getChildIterator(gIOServicePlane);
    if(!it)return nullptr;
    IOService *result=nullptr;
    while(auto *obj=it->getNextObject()){
        auto *service=OSDynamicCast(IOService,obj);
        if(!service || service->isInactive())continue;
        if(service->metaCast("IOHIDEventServiceUserClient") && parent->metaCast("IOHIDEventDriver")){
            service->retain();
            result=service;
        }else result=copyEventClient(service,depth-1);
        if(result)break;
    }
    it->release();
    return result;
}
static long long queueNumber(OSDictionary *dict,const char *key){
    auto *n=dict?OSDynamicCast(OSNumber,dict->getObject(key)):nullptr;
    return n?static_cast<long long>(n->unsigned64BitValue()):-1LL;
}
static void reportTouch(IOService *hid,unsigned rawId,uint16_t rawX,uint16_t rawY){
    plrtouch::Stats s{};
    if(!plr_touch_snapshot(hid,&s))return;
    PlrEdgeDiag e{};
    plr_touch_edge_diag(&e);
    auto *client=copyEventClient(hid,4);
    auto *debug=client?client->copyProperty("DebugState"):nullptr;
    auto *xml=debug?OSSerialize::withCapacity(4096):nullptr;
    OSObject *obj=xml && debug->serialize(xml)?OSUnserializeXML(xml->text()):nullptr;
    auto *state=OSDynamicCast(OSDictionary,obj);
    auto *q=state?OSDynamicCast(OSDictionary,state->getObject("EventQueue")):nullptr;
    IOLog("PLR touch lift=%llu hid=%llu reject=%llu invalid=%llu client=%u enqueue=%lld drop=%lld type=%lld head=%lld tail=%lld edge=%u/%u/%u/%u/%u/%u/%u last=%u:%d,%d,%x,%u raw=%u:%u,%u\n",
          s.lifts,s.accepted,s.rejected,s.invalid,unsigned(client!=nullptr),
          queueNumber(state,"EnqueueEventCount"),queueNumber(state,"DroppedEventCount"),
          queueNumber(state,"LastEventType"),queueNumber(q,"head"),queueNumber(q,"tail"),
          e.installStatus,e.copiedSlots,e.badSlot,e.dispatchCalls,e.begun,e.edgeHits,e.skipped,
          e.lastIdx,e.lastX,e.lastY,e.lastMask,e.lastEdge,rawId,rawX,rawY);
    OSSafeReleaseNULL(obj);
    OSSafeReleaseNULL(xml);
    OSSafeReleaseNULL(debug);
    OSSafeReleaseNULL(client);
}
// Worker-local only. Poll a real GPIO at absolute deadlines, never synthesize
// a sensor report or coalesce any physical packet. Protocol delays stay intact.
struct TouchPoll {
    struct Series {
        uint64_t peak=0;
        unsigned total=0,bins[7]{};
        void add(uint64_t elapsed){
            const unsigned i=elapsed<1000?0:elapsed<2000?1:elapsed<4000?2:
                             elapsed<8000?3:elapsed<16000?4:elapsed<34000?5:6;
            ++bins[i]; ++total;
            if(elapsed>peak)peak=elapsed;
        }
    } stats[5]{};
    unsigned batch=0,fast=0,reads=0,accepted=0,errors=0,skipped=0,unpaired=0;
    uint64_t first=0,last=0,readPeak=0,dispatchPeak=0;
    uint64_t previousAttn=0,previousHidUs=0;
    unsigned previousSeq=0,slowSeq=0;
    uint64_t slowAttn=0,slowRead=0,slowHid=0;
    uint64_t step=0,slot=0,expires=0;
    static uint64_t us(uint64_t ticks){
        uint64_t ns=0;
        absolutetime_to_nanoseconds(ticks,&ns);
        return ns/1000;
    }
    void configure(){
        nanoseconds_to_absolutetime(1000000ULL,&step);
        if(step<4 || step>UINT64_MAX/16)step=0;
    }
    void resetClock(){slot=expires=0;}
    void sample(uint64_t start,uint64_t read,uint64_t end,int rc,bool ok,bool sent,bool held){
        if(!reads)first=start;
        last=end;
        ++reads;
        const bool valid=rc==1 && ok;
        const bool timed=start && start<=read && read<=end;
        if(rc<0 || (rc==1 && !ok))++errors;
        if(valid && sent)++accepted;
        if(timed){
            if(read-start>readPeak)readPeak=read-start;
            if(rc==1 && end-read>dispatchPeak)dispatchPeak=end-read;
            stats[2].add(us(read-start));
        }
        if(valid && timed){
            if(previousAttn && previousAttn<=start)stats[0].add(us(start-previousAttn));
            previousAttn=held?start:0;
            if(sent){
                uint64_t stamp=0;
                const unsigned seq=plr_last_hid(end,&stamp);
                // The accepted HID timestamp is recorded in the workloop.
                // The later synchronous return bounds it, never replaces it.
                const uint64_t a=us(start),b=us(read);
                if(seq && seq!=previousSeq && stamp>=b && stamp<=us(end)){
                    if(previousSeq && seq==previousSeq+1u && stamp>=previousHidUs)
                        stats[1].add(stamp-previousHidUs);
                    if(!slowSeq || stamp-a>stats[3].peak){
                        slowSeq=seq;slowAttn=a;slowRead=b;slowHid=stamp;
                    }
                    stats[3].add(stamp-a);
                    previousSeq=seq;
                    previousHidUs=stamp;
                }else{
                    ++unpaired;
                    previousSeq=0;
                }
            }
            if(!held)previousSeq=0;
        }else if(rc || !timed){
            if(valid && sent)++unpaired;
            previousSeq=0;
            previousAttn=0;
        }
        // Only changed, delivered reports with contacts renew this 8 ms tail.
        if(!valid || !sent || !held || !timed || !step || start>UINT64_MAX-8*step){
            resetClock();
            return;
        }
        if(!slot || start<slot || start>expires)slot=start;
        expires=start+8*step;
    }
    uint64_t deadline(uint64_t now){
        if(!slot || now<slot || now>=expires){
            if(slot && now>=expires)skipped+=unsigned((expires-slot)/step);
            resetClock();
            return 0;
        }
        // O(1) skip past missed slots and leave >= 1/4 step to sleep. Never
        // replay multiple overdue transfers or add processing time per period.
        const uint64_t advance=(now-slot+(step+3)/4+step-1)/step;
        const uint64_t remaining=(expires-slot)/step;
        if(advance>remaining){
            skipped+=unsigned(remaining);
            resetClock();
            return 0;
        }
        skipped+=unsigned(advance-1);
        slot+=advance*step;
        ++fast;
        return slot;
    }
    void pause(unsigned fallbackMS){
        const uint64_t due=slot?deadline(mach_absolute_time()):0;
        if(due){
            // The sole worker sleeps outside HID and SPI critical sections.
            if(assert_wait_deadline((event_t)&slot,THREAD_UNINT,due)==THREAD_WAITING)
                thread_block(THREAD_CONTINUE_NULL);
            const uint64_t woke=mach_absolute_time();
            if(woke>=due){
                stats[4].add(us(woke-due));
                return;
            }
            resetClock();
        }
        IOSleep(fallbackMS);
    }
    void report(){
        if(!reads)return;
        // Deferred until the existing idle-after-lift report. No hot-path I/O.
        ++batch;
        IOLog("PLR touchio v1 first_us=%llu last_us=%llu reads=%u accepted=%u errors=%u fast=%u read_peak_us=%llu dispatch_peak_us=%llu\n",
              us(first),us(last),reads,accepted,errors,fast,us(readPeak),us(dispatchPeak));
        for(unsigned kind=0;kind<5;kind++){
            const auto &s=stats[kind];
            const auto &b=s.bins;
            IOLog("PLR touchstat v1 n=%u kind=%u total=%u bins=%u,%u,%u,%u,%u,%u,%u peak_us=%llu\n",
                  batch,kind,s.total,b[0],b[1],b[2],b[3],b[4],b[5],b[6],s.peak);
        }
        IOLog("PLR touchmark v1 n=%u hid=%u attn_us=%llu read_us=%llu hid_us=%llu skipped=%u unpaired=%u\n",
              batch,slowSeq,slowAttn,slowRead,slowHid,skipped,unpaired);
        const auto period=step;
        const unsigned previous=batch;
        *this={};
        step=period;batch=previous;
    }
};
int read_packet(void *ctx,uint8_t *data,size_t size){
    uint8_t dummy[S3910_PAYLOAD_MAX+7];
    if(!size || size>sizeof(dummy))return GENI_ERR_PARAM;
    memset(dummy,0xff,size);
    return plrspi::transfer(static_cast<geni_spi *>(ctx),dummy,data,size);
}
int write_packet(void *ctx,const uint8_t *data,size_t size){
    return plrspi::transfer(static_cast<geni_spi *>(ctx),data,nullptr,size);
}
int read_gpi(void *ctx,uint8_t *data,size_t size){
    return plrhbp::sendPacket(static_cast<OSObject *>(ctx),nullptr,data,size);
}
int write_gpi(void *ctx,const uint8_t *data,size_t size){
    return plrhbp::sendPacket(static_cast<OSObject *>(ctx),data,nullptr,size);
}
void wait_packet(void *,unsigned ms){IOSleep(ms);}
// Trogdor k46, narrowed to our physical digitizer. 22G100's generic
// personality defers matching. Leave it and all other HID devices alone.
bool install_digitizer(){
    static const char match[] =
        "<array><dict>"
        "<key>CFBundleIdentifier</key><string>com.apple.iokit.IOHIDFamily</string>"
        "<key>IOClass</key><string>IOHIDEventDriver</string>"
        "<key>IOProviderClass</key><string>IOHIDInterface</string>"
        "<key>IOParentMatch</key><dict>"
        "<key>IOProviderClass</key><string>PlrTouchDevice</string></dict>"
        "<key>Transport</key><string>SPI</string>"
        "<key>DeviceUsagePairs</key><array><dict>"
        "<key>DeviceUsagePage</key><integer>13</integer>"
        "<key>DeviceUsage</key><integer>4</integer></dict></array>"
        "<key>IOProviderMergeProperties</key><dict>"
        "<key>Built-In</key><true/>"
        "<key>DisplayIntegrated</key><true/>"
        "<key>PrimaryUsagePage</key><integer>13</integer>"
        "<key>PrimaryUsage</key><integer>4</integer></dict>"
        "<key>HIDDefaultBehavior</key><string></string>"
        "<key>IOProbeScore</key><integer>1000</integer>"
        "</dict></array>";
    OSObject *obj=OSUnserializeXML(match);
    auto *drivers=OSDynamicCast(OSArray,obj);
    bool added=drivers && gIOCatalogue && gIOCatalogue->addDrivers(drivers,false);
    OSSafeReleaseNULL(obj);
    return added;
}
bool install_buttons(){
    static const char match[] =
        "<array><dict>"
        "<key>CFBundleIdentifier</key><string>com.apple.iokit.IOHIDFamily</string>"
        "<key>IOClass</key><string>IOHIDEventDriver</string>"
        "<key>IOProviderClass</key><string>IOHIDInterface</string>"
        "<key>IOParentMatch</key><dict>"
        "<key>IOProviderClass</key><string>PlrButtonDevice</string></dict>"
        "<key>Transport</key><string>SPMI</string>"
        "<key>DeviceUsagePairs</key><array><dict>"
        "<key>DeviceUsagePage</key><integer>12</integer>"
        "<key>DeviceUsage</key><integer>1</integer></dict></array>"
        "<key>HIDDefaultBehavior</key><string></string>"
        "<key>IOProbeScore</key><integer>1000</integer>"
        "</dict></array>";
    OSObject *obj=OSUnserializeXML(match);
    auto *drivers=OSDynamicCast(OSArray,obj);
    bool added=drivers && gIOCatalogue && gIOCatalogue->addDrivers(drivers,false);
    OSSafeReleaseNULL(obj);
    return added;
}
bool register_hid(){
    if(__atomic_load_n(&registered,__ATOMIC_ACQUIRE)==2)return true;
    // The 22G100 digitizer personality is codeless. IOHIDFamily owns its class.
    if(OSKextLoadKextWithIdentifier("com.apple.iokit.IOHIDFamily")!=kOSReturnSuccess)return false;
    auto *name=OSSymbol::withCString("IOHIDDevice");
    auto *meta=name?OSMetaClass::getMetaClassWithName(name):nullptr;
    OSSafeReleaseNULL(name);
    if(!meta || meta->getClassSize()!=208)return false;
    unsigned fresh=0;
    if(!__atomic_compare_exchange_n(&registered,&fresh,1,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))return fresh==2;
    void *h=OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if(!h){__atomic_store_n(&registered,0,__ATOMIC_RELEASE);return false;}
    plr_hid_init();
    if(OSMetaClass::postModLoad(h)!=kOSReturnSuccess)return false;
    __atomic_store_n(&registered,2,__ATOMIC_RELEASE);
    return true;
}
}
IOReturn plr_supply_touch(const PlrTouchBus &bus){
    if(!bus.nub || !bus.owner || !bus.acquire || !bus.release || !bus.asserted ||
       bus.nub->isInactive() || strcmp(bus.nub->getName(),"plr-touch"))return kIOReturnBadArgument;
    auto *copy=IOMallocType(PlrTouchBus);
    if(!copy)return kIOReturnNoMemory;
    *copy=bus;
    copy->owner->retain();
    copy->nub->retain();
    if(!pending.offer(copy)){
        copy->nub->release();copy->owner->release();IOFreeType(copy,PlrTouchBus);return kIOReturnBusy;
    }
    return kIOReturnSuccess;
}
class PlrTouchTransport final: public IOService {
    OSDeclareDefaultStructors(PlrTouchTransport)
    unsigned stopping=0;
    geni_spi spi{};
    s3910 controller{};
    IOService *buttonHid=nullptr;
    bool buttonAttached=false;
    bool live(){return !__atomic_load_n(&stopping,__ATOMIC_ACQUIRE) && !isInactive();}
    void startButtons(){
        if(buttonHid || !live())return;
        if(!register_hid()){IOLog("PLR buttons HID registration unavailable\n");return;}
        bool added=install_buttons();
        IOLog("PLR buttons HID match added=%u\n",unsigned(added));
        auto *dev=plr_button_allocate();
        if(!dev){IOLog("PLR buttons HID allocation failed\n");return;}
        bool attached=dev->init() && dev->attach(this);
        if(attached && live() && dev->start(this)){
            buttonHid=dev;
            buttonAttached=true;
            IOLog("PLR buttons HID started\n");
            return;
        }
        IOLog("PLR buttons HID start failed attached=%u\n",unsigned(attached));
        if(attached)dev->detach(this);
        dev->release();
    }
    void stopButtons(){
        if(!buttonHid)return;
        buttonHid->stop(this);
        if(buttonAttached)buttonHid->detach(this);
        buttonHid->release();
        buttonHid=nullptr;
        buttonAttached=false;
    }
    void pump(PlrTouchBus &bus,unsigned hz,unsigned select){
        if(!spi.se.rd || !spi.se.wr || !spi.se.delay_us || !spi.wrapper.rd || !hz)return;
        if(spi.use_dma && (!plr_spi_domain_live() || spi.dma.tx_phys!=PLR_SPI_IOVA ||
           spi.dma.rx_phys!=PLR_SPI_IOVA+4096 || spi.dma.size!=4096))return;
        plrtouch::Layout layout{};
        if(!plr_console_geometry(layout) || spi.allow_fifo_disabled)return;
        if(spi.info.fifo_disabled && !spi.use_dma) {
            // GPI owns CS sequencing, DMA queues and clock selection. Do
            // not switch the engine to FIFO or program the SE DMA registers.
            if(!plrhbp::running(bus.owner))return;
            controller.bus={bus.owner,read_gpi,write_gpi,wait_packet};
        } else {
            int rc=geni_spi_init(&spi);
            if(!rc)rc=geni_spi_setup(&spi,0,0);
            if(!rc)rc=geni_spi_set_clock(&spi,10000000,hz,select);
            if(rc){IOLog("PLR SPI4 setup=%d\n",rc);return;}
            spi.se.wr(spi.se.ctx,0x278,50u<<10);
            controller.bus={&spi,read_packet,write_packet,wait_packet};
        }
        int startResult=s3910_start(&controller);
        IOLog("PLR S3910 start=%d stage=%s limits=%ux%u\n",startResult,
              controller.stage?controller.stage:"none",controller.max_x,controller.max_y);
        if(startResult || !live())return;
        if(!register_hid()){IOLog("PLR S3910 HID registration unavailable\n");return;}
        if(spi.use_dma){
            bool added=install_digitizer();
            IOLog("PLR S3910 HID match added=%u\n",unsigned(added));
        }
        auto *hid=plr_touch_allocate(layout);
        if(!hid){IOLog("PLR S3910 HID allocation failed\n");return;}
        bool attached=hid->init() && hid->attach(this);
        if(attached && live() && hid->start(this)){
            IOLog("PLR S3910 HID started\n");
            bool published=false,contact=false,pollError=false;
            bool touching=false;
            TouchPoll poll{};
            poll.configure();
            unsigned idlePolls=0,reports=0;
            unsigned retry=0;
            unsigned rawId=0;
            uint16_t rawX=0,rawY=0;
            while(live() && plrhbp::running(bus.owner)){
                // Attach properties and edge wrapper as soon as IOHIDEventDriver matches.
                if(!published){
                    ++retry;
                    published=plr_touch_publish_display(hid);
                    if(published)IOLog("PLR S3910 IOHIDEventDriver integrated\n");
                    else if(retry==513)IOLog("PLR S3910 IOHIDEventDriver pending\n");
                }
                if(!controller.ready){
                    if(s3910_start(&controller))IOSleep(250);
                    continue;
                }
                if(!bus.asserted(bus.owner)){
                    if(idlePolls && !--idlePolls){
                        reportTouch(hid,rawId,rawX,rawY);
                        poll.report();
                    }
                    poll.pause(4);
                    continue;
                }
                const uint64_t start=mach_absolute_time(); // first observed asserted ATTN
                s3910_frame frame{};
                bool ok=false,accepted=false;
                int rc=s3910_poll(&controller,&frame);
                const uint64_t read=mach_absolute_time();
                if(rc<0){
                    if(!pollError)IOLog("PLR S3910 first poll error=%d stage=%s\n",rc,
                                        controller.stage?controller.stage:"none");
                    pollError=true;
                    touching=false;
                    idlePolls=0;
                    ace6t_publish_physical_touch(0,nullptr,nullptr,nullptr);
                    controller.ready=0;
                }else if(rc==1){
                    const auto c=plrtouch::Contacts::unpack(frame);
                    if(c.count){
                        rawId=c.ids[0];rawX=c.xs[0];rawY=c.ys[0];
                        if(!contact)IOLog("PLR S3910 first sensor contacts=%u id=%u x=%u y=%u\n",
                                          c.count,rawId,rawX,rawY);
                    }
                    contact|=c.count!=0;
                    ok=plr_touch_publish_contacts(c,accepted);
                    if(c.count)idlePolls=0;
                    else if(touching && ok){
                        if(reports<24 || (reports%16)==0)idlePolls=16;
                        ++reports;
                    }
                    touching=c.count!=0;
                }
                poll.sample(start,read,mach_absolute_time(),rc,ok,accepted,touching);
                poll.pause(2);
            }
            hid->stop(this);
        } else IOLog("PLR S3910 HID start failed attached=%u\n",unsigned(attached));
        if(attached)hid->detach(this);
        hid->release();
    }
    void run(){
        PlrTouchBus *bus=nullptr;
        for(unsigned n=0;n<300 && live();++n){
            bus=pending.poll();
            if(bus)break;
            // Only the matching plr-touch nub can claim the board's service.
            IORegistryEntry *entry=copyParentEntry(gIOServicePlane);
            IOService *nub=OSDynamicCast(IOService,entry);
            if(nub)(void)plrpanel::offerTouch(this,nub);
            OSSafeReleaseNULL(entry);
            bus=pending.poll();
            if(bus)break;
            IOSleep(100);
        }
        if(!bus)bus=pending.close();
        if(!bus){IOLog("PLR touch: no SPI lease\n");return;}
        // The grant is a one-shot. The display and USB initialization must
        // run independently. Hold no nub, clock, rail or DMA lease while
        // waiting for the first successful scanout.
        unsigned busy=0;
        while(live() && !bus->nub->isInactive() && !plr_frame_progress(&busy))IOSleep(100);
        startButtons();
        plrtouch::Layout layout{};
        unsigned clock=0,source=0;
        if(live() && !bus->nub->isInactive() && plr_console_geometry(layout) &&
           bus->nub==getProvider() && bus->nub->open(this)){
            if(live() && bus->acquire(bus->owner,&spi,&clock,&source)){
                if(live() && plrhbp::running(bus->owner))pump(*bus,clock,source);
                bus->release(bus->owner);
            }else IOLog("PLR SPI4 acquire failed\n");
            bus->nub->close(this);
        } else IOLog("PLR SPI4 display or nub unavailable\n");
        stopButtons();
        bus->owner->release();bus->nub->release();IOFreeType(bus,PlrTouchBus);
    }
    static void worker(void *arg,wait_result_t){
        auto *self=static_cast<PlrTouchTransport *>(arg);
        self->run();self->release();thread_terminate(current_thread());
    }
public:
    bool start(IOService *parent) override {
        if(!IOService::start(parent))return false;
        thread_t t=THREAD_NULL;
        retain();
        if(kernel_thread_start(worker,this,&t)!=KERN_SUCCESS){
            release();IOService::stop(parent);return false;
        }
        thread_deallocate(t);
        return true;
    }
    void stop(IOService *parent) override {
        __atomic_store_n(&stopping,1,__ATOMIC_RELEASE);
        IOService::stop(parent);
    }
};
OSDefineMetaClassAndStructors(PlrTouchTransport,IOService)
