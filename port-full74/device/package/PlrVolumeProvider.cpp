// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrGroup.hpp"
#include "PlrInbox.hpp"
#include "PlrVolumeLease.hpp"
#include "PlrLifetime.h"
#include "PlrRadioMap.h"
#include "PlrBoardOwner.hpp"
#include "PlrCarveCheck.h"
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include "PlrHandoff.hpp"
#include "PlrReceiptCheck.hpp"
#include <arm64/proc_reg.h>
#include <pexpert/device_tree.h>
#include <pexpert/pexpert.h>
#include <pexpert/arm64/boot.h>
#include <machine/machine_routines.h>
#include <vm/pmap.h>
// Declared in osfmk/arm/pmap/pmap.h for Mach internals.
extern "C" boolean_t pmap_valid_page(ppnum_t);
extern "C" uint64_t pmap_get_arm64_prot(pmap_t,vm_offset_t);
extern "C" const pmap_t kernel_pmap;
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/storage/IOBlockStorageDevice.h>
#include <libkern/OSKextLib.h>
#include <kern/thread.h>
#include <mach/kmod.h>
extern kmod_info_t g_kernel_kmod_info;
extern "C" {
    extern unsigned long gPhysBase, gPhysSize;
    extern unsigned plr_init_calls,plr_init_enter,plr_init_return,plr_init_error;
    extern uint64_t cs_native4k_bytes;
    extern unsigned long cs_native4k_ready_blobs;
    void plr_boot_progress(unsigned, unsigned);
    void plr_time_sample(unsigned);
    void sheng_software_aes_probe(void);
    void plr_cpu_display_publish(void);
    void plr_battery_probe(void);
    void plr_backlight_probe(void);
    void plr_camera_probe(void);
    void plr_smp_report(void);
}
extern "C" void plr_base_init() __asm__("__GLOBAL__sub_I_IOBlockStorageDevice.cpp");
extern "C" void plr_group_init() __asm__("__GLOBAL__sub_I_Group.cpp");
namespace {
struct Loan { OSObject *owner; plrgroup::Inventory inventory; };
PlrInbox<Loan> loan;
const OSMetaClass *parentClass;
unsigned started;
// A trusted owner still supplies the permission and DMA inventory. Validate
// actual address translations without reading from a proposed virtual span.
#include "PlrMatchesBoot.inc"
}
extern "C" const OSMetaClass *plr_storage_parent(){return parentClass;}
// Only from the sleepable boot sampler, before any waitQuiet panic. The
// root count is a hint. The original timeout path resolves the busy leaves.
extern "C" void plr_io_sample(unsigned sec){
    auto *root=IOService::getServiceRoot();
    if(!root)return;
    unsigned busy=root->getBusyState();
    printf("PLR registry T%u root=%u\n",sec,busy);
    if(!busy)return;
    auto *it=IORegistryIterator::iterateOver(root,gIOServicePlane,kIORegistryIterateRecursively);
    if(!it)return;
    for(unsigned seen=0,reported=0;seen<768 && reported<10;seen++){
        auto *obj=it->getNextObject();
        if(!obj)break;
        auto *s=OSDynamicCast(IOService,obj);
        if(s && s->getBusyState()){
            printf("PLR busy T%u %s count=%u\n",sec,s->getName(),s->getBusyState());
            reported++;
        }
    }
    it->release();
}

// Kernel-only handoff. The owner must pin the reservations and freeze mappings
// for this entire boot. No addresses or access claims are taken from a DT blob.
IOReturn plr_supply_volumes(OSObject *owner,const plrgroup::Inventory *source){
    if(!owner || !source)return kIOReturnBadArgument;
    auto *snapshot=IOMallocType(Loan);
    auto *check=IOMallocType(plrgroup::Inputs);
    if(!snapshot || !check){
        if(snapshot)IOFreeType(snapshot,Loan);
        if(check)IOFreeType(check,plrgroup::Inputs);
        return kIOReturnNoMemory;
    }
    snapshot->inventory=*source;
    DTEntry chosen=nullptr;
    const void *wire=nullptr;
    unsigned size=0;
    const bool valid=SecureDTLookupEntry(nullptr,"/chosen",&chosen)==kSuccess &&
        SecureDTGetProperty(chosen,PLR_FW_PROPERTY,&wire,&size)==kSuccess &&
        plrfw::validate(wire,size,snapshot->inventory);
    auto err=valid?plrgroup::inspect(snapshot->inventory,*check):plrgroup::Error::Owner;
    IOFreeType(check,plrgroup::Inputs);
    if(err!=plrgroup::Error::OK){IOFreeType(snapshot,Loan);return kIOReturnBadArgument;}
    for(unsigned i=0;i<snapshot->inventory.mapped;i++){
        const auto &span=snapshot->inventory.maps[i].extent;
        if(!PlrCheckVolumeCarveout(span.at,span.bytes,i>=PLR_FW_IMAGES)){
            IOFreeType(snapshot,Loan);
            return kIOReturnBadArgument;
        }
    }
    snapshot->owner=owner;
    owner->retain();
    if(!loan.offer(snapshot)){
        owner->release();IOFreeType(snapshot,Loan);return kIOReturnBusy;
    }
    return kIOReturnSuccess;
}
class PlrVolumeProvider final : public IOService {
    OSDeclareDefaultStructors(PlrVolumeProvider)
    #include "PlrBootLease.inc"
    void publish(){
        Loan *s=nullptr;
        bool requested=false;
        for(unsigned i=0;i<300 && !isInactive();++i){
            s=loan.poll();
            if(s)break;
            if(!requested){
                auto rc=takeBootLease();
                requested=rc!=kIOReturnUnsupported && rc!=kIOReturnNotReady;
                if(requested && rc!=kIOReturnSuccess){ IOLog("PLR boot lease failure %x\n",rc); break; }
            }
            plr_dispatch_volume_lease(false,!isInactive());
            s=loan.poll();
            if(s)break;
            IOSleep(100);
        }
        // Atomically collect a last racing offer, or retire the unused route.
        plr_dispatch_volume_lease(true,!s && !isInactive());
        if(!s)s=loan.close();
        if(!s){IOLog("PLR volumes: handoff timed out\n");return;}
        publishLoan(s);
        s->owner->release();
        IOFreeType(s,Loan);
    }
    void publishLoan(const Loan *s){
        if(isInactive()){IOLog("PLR volumes: missing pinned handoff or stopped\n");return;}
        if(!matchesBoot(s->inventory)){IOLog("PLR volumes: boot window or physical mapping mismatch\n");return;}
        if(OSKextLoadKextWithIdentifier("com.apple.iokit.IOStorageFamily")!=kOSReturnSuccess){
            IOLog("PLR volumes: IOStorageFamily unavailable\n");return;
        }
        const OSSymbol *name=OSSymbol::withCString("IOBlockStorageDevice");
        parentClass=name?OSMetaClass::getMetaClassWithName(name):nullptr;
        if(name)name->release();
        if(!parentClass || parentClass->getClassSize()!=sizeof(IOBlockStorageDevice) ||
           OSKextLoadKextWithIdentifier("com.apple.filesystems.apfs")!=kOSReturnSuccess){
            IOLog("PLR volumes: incompatible storage ABI or APFS unavailable\n");return;
        }
        void *handle=OSMetaClass::preModLoad(g_kernel_kmod_info.name);
        if(!handle)return;
        plr_base_init();
        plr_group_init();
        if(OSMetaClass::postModLoad(handle)!=kOSReturnSuccess || isInactive())return;
        auto result=plr_publish_group(this,s->owner,&s->inventory);
        IOLog("PLR volumes: status=%x phase=%u slot=%u published=%u\n",result.status,result.phase,result.slot,result.registered);
        // The crypto provider is live and postModLoad has released the class lock.
        // Nuwa's worker loads the original family and publishes only after its KAT.
        if(!result.status) {
            sheng_software_aes_probe();
            // First discovery is cached. Publish on this one-shot thread before
            // the render server starts, outside both volume and class locks.
            plr_cpu_display_publish();
            // The battery's own work loop polls after registration. No gauge
            // or charger operation is part of the mount or display path.
            plr_battery_probe();
            plr_backlight_probe();
            plr_camera_probe();
        }
    }
    static void worker(void *arg,wait_result_t){
        auto *p=static_cast<PlrVolumeProvider *>(arg);
        p->publish();
        // Keep the boot/USB window schedulable on this board without a
        // platform wake hook. PM still owns thermal and low-power decisions.
        auto *pm=IOService::getPMRootDomain();
        IOPMDriverAssertionID hold=kIOPMUndefinedDriverAssertionID;
        // This worker has finished publishing and owns no I/O locks.
        // Sample independent counters without waiting on launchd or vnodes.
        // Values for concurrent PID 1 threads need not be a matched pair.
        for(unsigned sec=0;sec<300;) {
            unsigned interval=(sec<20 || (sec>=120 && sec<240))?5u:20u;
            IOSleep(interval*1000);
            sec+=interval;
            if(sec==120 && pm){
                hold=pm->createPMAssertion(kIOPMDriverAssertionCPUBit |
                    kIOPMDriverAssertionPreventSystemIdleSleepBit,
                    kIOPMDriverAssertionLevelOn,p,"local.plr110.firstboot");
                IOLog("PLR PM boot hold=%d T%u\n",hold!=kIOPMUndefinedDriverAssertionID,sec);
            }
            unsigned calls=__atomic_load_n(&plr_init_calls,__ATOMIC_RELAXED);
            if(!calls)continue;
            if(sec==60 || sec==100)plr_time_sample(sec);
            if(sec>=120)plr_boot_progress(sec,calls);
            if(sec==180 || sec==220 || sec==300)plr_smp_report();
            if(sec>20 && sec%20)continue;
            unsigned e=__atomic_load_n(&plr_init_error,__ATOMIC_RELAXED);
            IOLog("PLR +%us PID1 calls=%u in=%u out=%u lastErr=%u/%u CSread=%lluMiB ready=%lu\n",
                  sec,calls,
                  __atomic_load_n(&plr_init_enter,__ATOMIC_RELAXED),
                  __atomic_load_n(&plr_init_return,__ATOMIC_RELAXED),e>>16,e&65535u,
                  (unsigned long long)(__atomic_load_n(&cs_native4k_bytes,__ATOMIC_RELAXED)>>20),
                  __atomic_load_n(&cs_native4k_ready_blobs,__ATOMIC_RELAXED));
        }
        if(hold!=kIOPMUndefinedDriverAssertionID){
            auto rc=pm->releasePMAssertion(hold);
            IOLog("PLR PM release T300 rc=%x\n",unsigned(rc));
        }
        // Sampling ends independently of the T300 power assertion. Leave
        // the screen untouched after T300, including if the UI is healthy.
        for(unsigned sec=320;sec<=360;sec+=40){
            IOSleep(sec==320?20000:40000);
            plr_time_sample(sec);
        }
        p->release();
        thread_terminate(current_thread());
    }
public:
    bool start(IOService *parent) override {
        if(!IOService::start(parent))return false;
        if(__atomic_exchange_n(&started,1,__ATOMIC_ACQ_REL)){IOService::stop(parent);return false;}
        thread_t t=THREAD_NULL;
        retain();
        if(kernel_thread_start(worker,this,&t)!=KERN_SUCCESS){
            __atomic_store_n(&started,0,__ATOMIC_RELEASE);
            release();
            IOService::stop(parent);return false;
        }
        thread_deallocate(t);
        return true;
    }
};
OSDefineMetaClassAndStructors(PlrVolumeProvider,IOService)

// Export the loader-staged NGPUADD2 payload from /chosen/memory-map/GpuAddon.
extern "C" int native_ram_block_gpu_addon(const uint8_t **data,uint64_t *bytes) {
    if(!data || !bytes)return 0;
    *data=nullptr;*bytes=0;
    IORegistryEntry *map=IORegistryEntry::fromPath("/chosen/memory-map",gIODTPlane);
    if(!map)return 0;
    OSData *range=OSDynamicCast(OSData,map->getProperty("GpuAddon"));
    uint64_t physical=0,size=0;
    if(range && range->getLength()==16){
        memcpy(&physical,range->getBytesNoCopy(),8);
        memcpy(&size,static_cast<const uint8_t *>(range->getBytesNoCopy())+8,8);
    }
    map->release();
    if(!size || size>(UINT64_C(64)<<20) || (physical&4095) ||
       physical<gPhysBase || size>gPhysSize || physical-gPhysBase>gPhysSize-size)return 0;
    *data=reinterpret_cast<const uint8_t *>(ml_static_ptovirt(physical));
    if(!*data)return 0;
    *bytes=size;
    return 1;
}
