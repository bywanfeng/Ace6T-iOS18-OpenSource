// SPDX-License-Identifier: BSD-2-Clause-Patent
// PLR110, D74AP 22G100. Provide a software WDT peripheral to the original
// AppleARMWatchdogTimer. It owns IOWatchdog, the user client and timeout policy.
// This boot-only peripheral cannot recover a stalled kernel scheduler.
#include <IOKit/IOService.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <libkern/c++/OSSymbol.h>
#include <mach/kmod.h>
#include <kern/thread_call.h>
#include <kern/clock.h>
#include <machine/machine_routines.h>
#include "PlrClockABI.h"

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
extern volatile uint32_t armcpu_registered, armcpu_smp_requested;
extern volatile uint32_t armcpu_cpu_init_completed, armcpu_smp_step[8], armcpu_smp_fail[8];
extern volatile int32_t armcpu_smp_psci_rc[8];
extern volatile uint32_t armcpu_core_sgi[8], armcpu_core_timer[8];
void plr_smp_report(void);
kern_return_t OSKextLoadKextWithIdentifier(const char *);
void plr_wd_static_init(void) __asm__("__GLOBAL__sub_I_PlrWatchdog.cpp");
void plr_watchdog_run(void);
void plr_watchdog_summary(void);
}

namespace {
unsigned stage, ticks, interrupts, returned, opens, last=static_cast<unsigned>(kIOReturnNotReady);
int accessResult=-1;
uint64_t publishedID, requestedID;
void setStage(unsigned s) { __atomic_store_n(&stage,s,__ATOMIC_RELEASE); }
}

// The physical watchdog on SM8845 is a different device. Never map its
// registers as Apple MMIO. Both the counter bank and panic scratch are RAM.
class PlrWatchdogClock final : public AppleARMIODevice {
    OSDeclareDefaultStructors(PlrWatchdogClock)
    struct Channel { uint32_t counter, limit, warning, control; };
    struct Interrupt { OSObject *target; IOInterruptAction action; void *context; unsigned enabled; };
    Interrupt irq[2]{};
    IOBufferMemoryDescriptor *memory[2]{};
    Channel *bank=nullptr;
    thread_call_t timer=nullptr;
    uint64_t frequency=0, previous=0;
    void schedule() {
        uint64_t at;
        clock_interval_to_deadline(1,NSEC_PER_SEC,&at);
        thread_call_enter_delayed_with_leeway(timer,nullptr,at,0,THREAD_CALL_DELAY_SYS_CRITICAL);
    }
    static void tick(thread_call_param_t arg,thread_call_param_t) {
        static_cast<PlrWatchdogClock *>(arg)->advance();
    }
    void advance() {
        const auto now=mach_absolute_time();
        uint64_t elapsed=now-previous;
        previous=now;
        __atomic_add_fetch(&ticks,1u,__ATOMIC_RELAXED);
        // As in qemu-t8030 hw/watchdog/apple_wdt.c, both counters reach
        // the same instant before any IRQ. D74AP's WD0 handler writes zero
        // to both counters. Never add pre-IRQ elapsed time after that reset.
        bool warn=false;
        for (unsigned i=0;i<2;i++) {
            Channel &r=bank[i];
            unsigned control=__atomic_load_n(&r.control,__ATOMIC_ACQUIRE);
            if (!(control&5u)) continue;
            uint32_t old=__atomic_load_n(&r.counter,__ATOMIC_RELAXED);
            uint64_t count=old+elapsed;
            uint32_t next=count>UINT32_MAX?UINT32_MAX:static_cast<uint32_t>(count);
            if (!__atomic_compare_exchange_n(&r.counter,&old,next,false,__ATOMIC_RELAXED,__ATOMIC_RELAXED)) continue;
            const uint32_t limit=__atomic_load_n(&r.limit,__ATOMIC_RELAXED);
            if ((control&4u) && count>=limit)
                panic("PLR watchdog channel %u expired old=%u dt=%llu limit=%u irq=%u/%u",
                      i,old,elapsed,limit,__atomic_load_n(&interrupts,__ATOMIC_RELAXED),
                      __atomic_load_n(&returned,__ATOMIC_RELAXED));
            if (i==0 && (control&1u) && count>=__atomic_load_n(&r.warning,__ATOMIC_RELAXED))
                warn=true;
        }
        if (warn && __atomic_load_n(&irq[0].enabled,__ATOMIC_ACQUIRE)) {
            __atomic_fetch_or(&bank[0].control,2u,__ATOMIC_RELAXED);
            __atomic_add_fetch(&interrupts,1u,__ATOMIC_RELAXED);
            irq[0].action(irq[0].target,irq[0].context,this,0);
            __atomic_add_fetch(&returned,1u,__ATOMIC_RELAXED);
            __atomic_fetch_and(&bank[0].control,~2u,__ATOMIC_RELAXED);
        }
        schedule();
    }
public:
    bool start(IOService *provider) override {
        if (!IOService::start(provider)) return false;
        mach_timebase_info_data_t tb{};
        clock_timebase_info(&tb);
        const uint64_t scaled=uint64_t(tb.denom)*NSEC_PER_SEC;
        if (!tb.numer || !tb.denom || (scaled%tb.numer)!=0) return false;
        frequency=scaled/tb.numer;
        for (auto &m:memory) {
            m=IOBufferMemoryDescriptor::withOptions(kIODirectionInOut,PAGE_SIZE,PAGE_SIZE);
            if (!m || !m->getBytesNoCopy()) return false;
            bzero(m->getBytesNoCopy(),PAGE_SIZE);
        }
        uint32_t version=1, panicBit=0;
        setName("plr110-software-watchdog");
        if (!setProperty("wdt-version",&version,sizeof(version)) ||
            !setProperty("panic-save-flag-bit",&panicBit,sizeof(panicBit)) ||
            !setProperty("no-pmu",kOSBooleanTrue)) return false;
        // Use XNU's timer interrupt dispatch. The original hardware IRQ
        // handler must not queue behind unrelated high-priority work.
        // Resolve the wired register bank before entering interrupt context.
        bank=static_cast<Channel *>(memory[0]->getBytesNoCopy());
        timer=thread_call_allocate_with_options(&PlrWatchdogClock::tick,this,
            THREAD_CALL_PRIORITY_HIGH,THREAD_CALL_OPTIONS_SIGNAL);
        return timer!=nullptr;
    }
    void run() { previous=mach_absolute_time(); schedule(); }
    uint64_t clockFrequency(unsigned index) override { return index==0?frequency:0; }
    IOMemoryMap *mapDeviceMemoryWithIndex(unsigned index,IOOptionBits options) override {
        return index<2 && memory[index]?memory[index]->map(options):nullptr;
    }
    IOReturn registerInterrupt(int i,OSObject *target,IOInterruptAction action,void *context) override {
        if ((unsigned)i>=2 || !target || !action) return kIOReturnBadArgument;
        if (irq[i].action) return kIOReturnExclusiveAccess;
        irq[i]={target,action,context,0};
        return kIOReturnSuccess;
    }
    IOReturn enableInterrupt(int i) override {
        if ((unsigned)i>=2 || !irq[i].action) return kIOReturnBadArgument;
        __atomic_store_n(&irq[i].enabled,1u,__ATOMIC_RELEASE);
        return kIOReturnSuccess;
    }
    IOReturn disableInterrupt(int i) override {
        if ((unsigned)i>=2) return kIOReturnBadArgument;
        __atomic_store_n(&irq[i].enabled,0u,__ATOMIC_RELEASE);
        return kIOReturnSuccess;
    }
};
OSDefineMetaClassAndStructors(PlrWatchdogClock, AppleARMIODevice)

// Read-only observation of the real IOKit decisions. Never open on the daemon's behalf.
extern "C" void plr_watchdog_access(IOService *service,unsigned type,int result) {
    uint64_t id=service->getRegistryEntryID();
    __atomic_store_n(&requestedID,id,__ATOMIC_RELAXED);
    __atomic_store_n(&accessResult,result,__ATOMIC_RELEASE);
    if (id==__atomic_load_n(&publishedID,__ATOMIC_ACQUIRE)) setStage(5);
    printf("PLR WDT %s type=%u mac=%d\n",service->getMetaClass()->getClassName(),type,result);
}
extern "C" void plr_watchdog_result(IOService *service,IOReturn result) {
    if (service->getRegistryEntryID()!=__atomic_load_n(&publishedID,__ATOMIC_ACQUIRE)) return;
    __atomic_store_n(&last,static_cast<unsigned>(result),__ATOMIC_RELAXED);
    if (!result) {
        __atomic_add_fetch(&opens,1u,__ATOMIC_RELAXED);
        setStage(6);
    }
    plr_watchdog_summary();
}
extern "C" unsigned plr_watchdog_progress(unsigned *entered,unsigned *completed) {
    *entered=__atomic_load_n(&interrupts,__ATOMIC_RELAXED);
    *completed=__atomic_load_n(&returned,__ATOMIC_RELAXED);
    return __atomic_load_n(&ticks,__ATOMIC_RELAXED);
}
extern "C" void plr_watchdog_summary(void) {
    printf("PLR WDT stage=%u ticks=%u irq=%u opens=%u last=%x\n",
        __atomic_load_n(&stage,__ATOMIC_ACQUIRE),__atomic_load_n(&ticks,__ATOMIC_RELAXED),
        __atomic_load_n(&interrupts,__ATOMIC_RELAXED),__atomic_load_n(&opens,__ATOMIC_RELAXED),
        __atomic_load_n(&last,__ATOMIC_RELAXED));
    printf("  mac=%d registered=%llx requested=%llx\n",
        __atomic_load_n(&accessResult,__ATOMIC_ACQUIRE),__atomic_load_n(&publishedID,__ATOMIC_ACQUIRE),
        __atomic_load_n(&requestedID,__ATOMIC_RELAXED));
}

extern "C" void plr_smp_report(void) {
    for (unsigned i=0;i<8;++i)
        printf("PLR SMP cpu=%u step=%u psci=%d fail=%u timer=%u ipi=%u\n",
            i,i ? armcpu_smp_step[i] : armcpu_registered,armcpu_smp_psci_rc[i],
            armcpu_smp_fail[i],armcpu_core_timer[i],armcpu_core_sgi[i]);
}

extern "C" void plr_watchdog_run(void) {
    setStage(1);
    const auto load=OSKextLoadKextWithIdentifier("com.apple.driver.AppleARMWatchdogTimer");
    auto *platform=IOService::getPlatform();
    auto *resources=IOService::getResourceService();
    const unsigned registered=armcpu_registered, smp=armcpu_smp_requested, cpus=ml_get_cpu_count();
    printf("PLR WDT init kext=%x platform=%d resources=%d cpuReg=%u smp=%u cpus=%u\n",
        unsigned(load),platform!=nullptr,resources!=nullptr,registered,smp,cpus);
    if (load || !platform || !resources || !registered) return;
    if (smp) {
        // XNU checks every processor's online state before returning
        // from ml_cpu_init_completed(). The step counters are diagnostics.
        for (unsigned retry=0; retry<200 && !__atomic_load_n(&armcpu_cpu_init_completed,__ATOMIC_ACQUIRE); ++retry)
            IOSleep(10);
        const bool ready=cpus==8 && __atomic_load_n(&armcpu_cpu_init_completed,__ATOMIC_ACQUIRE);
        printf("PLR SMP all-ready=%u count=%u\n",unsigned(ready),cpus);
        plr_smp_report();
        if (!ready) return;
    } else if (cpus!=1) return;
    // Match AppleARMSMP publication after scheduler completion.
    if (!resources->getProperty(gIOAllCPUInitializedKey))
        IOService::publishResource(gIOAllCPUInitializedKey,kOSBooleanTrue);
    if (!resources->getProperty(gIOAllCPUInitializedKey)) {
        printf("PLR WDT missing all-CPU readiness resource\n");
        return;
    }
    setStage(2);
    void *handle=OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) return;
    plr_wd_static_init();
    if (OSMetaClass::postModLoad(handle)) return;
    auto *clock=new PlrWatchdogClock;
    if (!clock || !clock->init() || !clock->attach(platform) || !clock->start(platform)) return;
    setStage(3);
    auto *object=OSMetaClass::allocClassWithName("AppleARMWatchdogTimer");
    auto *service=OSDynamicCast(IOService,object);
    if (!service || !service->metaCast("IOWatchdog") || !service->init() || !service->attach(clock)) return;
    __atomic_store_n(&publishedID,service->getRegistryEntryID(),__ATOMIC_RELEASE);
    if (!service->start(clock)) return;
    clock->run();
    setStage(4);
    plr_watchdog_summary();
}
