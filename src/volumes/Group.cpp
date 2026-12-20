// SPDX-License-Identifier: BSD-2-Clause-Patent
// Built independently of the standalone publication entry points.
#include "PlrGroup.hpp"
#include "ReadOnlyBody.inc"
#include "DataBody.inc"
#include "PlrOrder.hpp"
#include <IOKit/storage/IOMedia.h>
#include <IOKit/storage/IOStorageDeviceCharacteristics.h>
#include <IOKit/IOBSD.h>
#include <libkern/c++/OSNumber.h>
#include <kern/thread_call.h>
#include <pexpert/pexpert.h>
#include <sys/types.h>
namespace plrgroup {
namespace {
Gate once;
// Retain the specific three services for the boot. Consumers reject later
// registry substitutions even when a replacement has the same UUID.
IOService *pinned[Total]={};
unsigned committed;
// Same lifetime as the pinned Data provider. Keep the long-running sampler
// off the display and USB workers. Never wait behind the I/O being timed.
thread_call_t dataTimer;
void dataDeadline() {
    uint64_t deadline;
    clock_interval_to_deadline(60,NSEC_PER_SEC,&deadline);
    thread_call_enter_delayed(dataTimer,deadline);
}
void dataTick(thread_call_param_t,thread_call_param_t) {
    static unsigned number;
    plr_volatile_stats s{};
    auto *disk=__atomic_load_n(&committed,__ATOMIC_ACQUIRE)
        ? OSDynamicCast(PlrVolatileData,pinned[Data]) : nullptr;
    bool ok=disk && disk->tryStats(s);
    printf("PLR ramwatch v1 n=%u us=%llu ok=%u usedKiB=%llu poolKiB=%llu rd=%llu wr=%llu full=%llu alloc=%llu short=%llu\n",
           ++number,plrDataUs(),unsigned(ok),s.usedBytes>>10,s.poolBytes>>10,
           s.readOps,s.writeOps,s.spaceRefusals,s.allocRefusals,s.shortCopies);
    if (ok) disk->packIdle();
    dataDeadline();
}
void startDataWatch() {
    int enabled=0;
    if (!PE_parse_boot_argn("plr-ui-lag",&enabled,sizeof(enabled)) || enabled!=1) return;
    dataTimer=thread_call_allocate_with_options(dataTick,nullptr,THREAD_CALL_PRIORITY_LOW,THREAD_CALL_OPTIONS_ONCE);
    if (dataTimer) dataDeadline();
    else printf("PLR ramwatch unavailable\n");
}
bool diskName(const char *s){
    if(!s || strncmp(s,"disk",4))return false;
    s+=4;
    for(unsigned component=0;component<4;component++){
        if(*s<'0' || *s>'9')return false;
        do{++s;}while(*s>='0' && *s<='9');
        if(!*s)return true;
        if(*s++!='s')return false;
    }
    return false;
}
struct RegistryCursor {
    OSIterator *entries;
    const OSString *wanted;
    unsigned index;
    IOService *matched=nullptr;
    OSObject *next() {return entries->getNextObject();}
    bool valid() {return entries->isValid();}
    bool under(OSObject *candidate,IOService *window) {
        auto *media=OSDynamicCast(IOService,candidate);
        if(!media || media->isInactive() || !window || window->isInactive())return false;
        OSObject *property=media->copyProperty(kIOMediaUUIDKey);
        auto *id=OSDynamicCast(OSString,property);
        bool ok=id && id->isEqualTo(wanted);
        OSSafeReleaseNULL(property);
        OSObject *writable=media->copyProperty(kIOMediaWritableKey);
        ok=ok && permission(index,writable==kOSBooleanTrue || writable==kOSBooleanFalse,
                           writable==kOSBooleanTrue);
        OSSafeReleaseNULL(writable);
        if(!ok)return false;
        IORegistryIterator *parents=IORegistryIterator::iterateOver(
            media,gIOServicePlane,kIORegistryIterateRecursively|kIORegistryIterateParents);
        ok=parents && ufsMediaHasAncestor(*parents,window) && !media->isInactive();
        if(ok)matched=media;
        OSSafeReleaseNULL(parents);
        return ok;
    }
};
struct Worker {
    IOService *parent;
    OSObject *owner;
    const Inputs &in;
    IOService *device[Total]={};
    bool attached[Total]={};
    bool prepare(unsigned i) {
        bool ok=false;
        if(i==Data){
            auto *d=new PlrVolatileData;
            device[i]=d;
            ok=d && d->init(nullptr) && d->bind(owner,in.data)==kIOReturnSuccess;
        }else{
            auto *d=new PlrReadOnly;
            device[i]=d;
            ok=d && d->init(nullptr) && (i==System?d->bind(owner,&plr_SystemOS,&in.roots.system):
                                                       d->bind(owner,&plr_OS,&in.roots.os));
        }
        if(!ok)return false;
        attached[i]=device[i]->attach(parent);
        return attached[i];
    }
    bool validate(){
        for(unsigned i=0;i<Total;i++) {
            if(!device[i] || !attached[i] || device[i]->getProvider()!=parent)return false;
            for(unsigned j=0;j<i;j++)
                if(!memcmp(identity(i),identity(j),16))return false;
        }
        return true;
    }
    // Already on the caller's worker. Only continue if it is still live.
    bool schedule(){return !parent->isInactive();}
    void discard(unsigned i){
        if(attached[i])device[i]->detach(parent);
        attached[i]=false;
        OSSafeReleaseNULL(device[i]);
    }
    bool current(unsigned i) {
        IOService *d=device[i];
        return d && !d->isInactive() && !parent->isInactive() && d->getProvider()==parent &&
            (i==Data?plr_volatile_data_matches(d,identity(i)):plr_provider_matches(d,identity(i)));
    }
    Match lookup(unsigned i,IOService **found=nullptr) {
        if(!current(i))return Match::Ambiguous;
        IOService *d=device[i];
        char uuid[37];format(identity(i),uuid);
        OSDictionary *matching=IOService::serviceMatching("IOMedia");
        OSDictionary *rules=OSDictionary::withCapacity(1);
        OSString *target=OSString::withCString(uuid);
        Match rc=Match::Ambiguous;
        if(matching && rules && target && rules->setObject(kIOMediaUUIDKey,target) &&
           matching->setObject("IOPropertyMatch",rules)){
            OSIterator *it=IOService::getMatchingServices(matching);
            // copyExistingServices may return nullptr when no instance exists.
            if(it){
                RegistryCursor cursor{it,target,i};
                rc=unique(cursor,d);
                if(rc==Match::Unique && found){
                    cursor.matched->retain();*found=cursor.matched;
                }
                it->release();
            }else rc=Match::Absent;
        }
        OSSafeReleaseNULL(target);
        OSSafeReleaseNULL(rules);
        OSSafeReleaseNULL(matching);
        return rc;
    }
    bool begin(unsigned i){
        auto *d=device[i];
        return d && !parent->isInactive() && !d->isInactive() &&
            d->getProvider()==parent && d->start(parent);
    }
    void cancel(unsigned i){device[i]->stop(parent);}
    void announce(unsigned i){
        // UniXNU/RamBlock NativeRamBlock and ShengUfs NativeUfsBlock.
        // All three devices use pinned RAM. IOMediaBSDClient consults this
        // property for DKIOCISSOLIDSTATE, even on a compressed read-only disk.
        auto *properties=OSDictionary::withCapacity(1);
        auto *medium=OSString::withCString(kIOPropertyMediumTypeSolidStateKey);
        if(!properties || !medium ||
           !properties->setObject(kIOPropertyMediumTypeKey,medium) ||
           !device[i]->setProperty(kIOPropertyDeviceCharacteristicsKey,properties))
            IOLog("PLR medium property unavailable slot=%u\n",i);
        OSSafeReleaseNULL(medium);
        OSSafeReleaseNULL(properties);
        device[i]->registerService();
    }
    bool start(unsigned i){return activate(*this,i);}
    void delay(){IOSleep(100);}
    bool wait(unsigned i){return confirm(*this,i);}
    void dropLocalReferences(){
        // The service plane owns attached objects. Never detach registered
        // devices here: clients may have pending I/O even on a media timeout.
        for(auto *&d:device) { OSSafeReleaseNULL(d); }
    }
};
}
PlrGroupResult publish(IOService *parent,OSObject *owner,const Inventory *v){
    if(!parent || !owner || !v)return {kIOReturnBadArgument,0,Total,0};
    if(!once.acquire())return {kIOReturnBusy,0,Total,0};
    PlrGroupResult result={kIOReturnNoMemory,0,Total,0};
    parent->retain();owner->retain();
    auto *in=IOMallocType(Inputs);
    if(in){
        auto status=derive(*v,*in);
        if(status==Error::OK){
            Worker ops{parent,owner,*in};
            auto r=run(ops);
            IOReturn code=r.phase==UfsRootPhase::Complete?kIOReturnSuccess:
                r.phase==UfsRootPhase::Media?kIOReturnNotReady:kIOReturnError;
            result={code,static_cast<unsigned>(r.phase),r.index,r.published};
            if(code==kIOReturnSuccess){
                for(unsigned i=0;i<Total;i++){
                    pinned[i]=ops.device[i]; pinned[i]->retain();
                }
                __atomic_store_n(&committed,1u,__ATOMIC_RELEASE);
                startDataWatch();
            }
            ops.dropLocalReferences();
        }else result={kIOReturnBadArgument,0x100u+static_cast<unsigned>(status),Total,0};
        IOFreeType(in,Inputs);
    }
    owner->release();parent->release();
    if(!result.registered)once.releaseEmpty();
    return result;
}
}
PlrGroupResult plr_publish_group(IOService *parent,OSObject *owner,const plrgroup::Inventory *v){
    return plrgroup::publish(parent,owner,v);
}

// The three provider references are held until reset. This may take the
// Data lock, so it runs at the end of the independent sample worker only.
extern "C" void plr_data_sample(unsigned sec){
    using namespace plrgroup;
    plr_volatile_stats s{};
    if(__atomic_load_n(&committed,__ATOMIC_ACQUIRE) && plr_volatile_data_stats(pinned[Data],&s))
        printf("PLR data T%u KiB=%llu/%llu rd=%llu wr=%llu full=%llu alloc=%llu short=%llu\n",
               sec,s.usedBytes>>10,s.cap>>10,s.readOps,s.writeOps,
               s.spaceRefusals,s.allocRefusals,s.shortCopies);
}

extern "C" int plr_mount_source(unsigned index,dev_t *device,char *path,size_t length){
    using namespace plrgroup;
    if(index>=Total || !device || !path || length<64)return 0;
    for(unsigned n=0;n<310 && !__atomic_load_n(&committed,__ATOMIC_ACQUIRE);n++)IOSleep(100);
    if(!__atomic_load_n(&committed,__ATOMIC_ACQUIRE))return 0;
    auto *parent=pinned[index]->getProvider();
    if(!parent || parent->isInactive())return 0;
    auto *in=IOMallocType(Inputs);
    if(!in)return 0;
    Worker verify{parent,nullptr,*in};
    verify.device[index]=pinned[index];
    IOService *media=nullptr;
    const bool found=verify.lookup(index,&media)==Match::Unique;
    IOFreeType(in,Inputs);
    if(!found || !media)return 0;
    OSObject *name=media->copyProperty(kIOBSDNameKey);
    OSObject *majorNumber=media->copyProperty(kIOBSDMajorKey);
    OSObject *minorNumber=media->copyProperty(kIOBSDMinorKey);
    const auto *bsd=OSDynamicCast(OSString,name);
    const auto *maj=OSDynamicCast(OSNumber,majorNumber);
    const auto *min=OSDynamicCast(OSNumber,minorNumber);
    bool ok=bsd && maj && min && !media->isInactive() &&
        maj->unsigned64BitValue()<=255 && min->unsigned64BitValue()<=0xffffff &&
        bsd->getLength()<58 && diskName(bsd->getCStringNoCopy());
    if(ok){
        const uint32_t raw=(maj->unsigned32BitValue()<<24)|min->unsigned32BitValue();
        ok=raw!=UINT32_MAX;
        if(ok){
            *device=static_cast<dev_t>(raw);
            strlcpy(path,"/dev/",length);
            strlcat(path,bsd->getCStringNoCopy(),length);
        }
    }
    OSSafeReleaseNULL(name);
    OSSafeReleaseNULL(majorNumber);
    OSSafeReleaseNULL(minorNumber);
    media->release();
    return ok;
}
