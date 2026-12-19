/* SPDX-License-Identifier: MIT
 * PLR110 log-only integration, QcomXnuUsbDebug and UniXNU-nuwa (Darwin 24).
 * The firmware controller and firmware DMA buffers are never reused.
 */
#include <kern/thread.h>
#include <kern/kalloc.h>
#include <kern/processor.h>
#include <kern/clock.h>
#include <kern/sched_prim.h>
#include <kern/misc_protos.h>
#include "PlrUsbBackend.inc"

extern processor_t thread_bind(processor_t);
static unsigned int usb_state; /* 0 before worker, 1 preparing, 2 active, 3 refused */
static unsigned int host_ready;
static unsigned int queued_kib;
static unsigned int completed_polls;

void plr_usb_write(const char *str, int length);
void plr_usb_poll_stop(void);
void plr_usb_panic(const char *, size_t);
int plr_usb_console_attached(void);
void plr_usb_summary(void);
void plr_usb_run(void);
unsigned plr_usb_progress(unsigned *polls, unsigned *error);
uintptr_t plr_spi_smmu_window(void);

/* The SMMU mapping lives for the boot. USB configuration is complete
 * before release-publishing state 2. Its polling loop never edits routes. */
uintptr_t plr_spi_smmu_window(void)
{
    if (__atomic_load_n(&usb_state,__ATOMIC_ACQUIRE)<2 || !native.lease.active ||
        native.lease.stage!=8 || native.status.domain_result!=QusbDomainOkay)
        return 0;
    return (uintptr_t)native.smmu_va;
}

unsigned plr_usb_progress(unsigned *polls, unsigned *error)
{
    unsigned state = __atomic_load_n(&usb_state,__ATOMIC_ACQUIRE);
    *polls = __atomic_load_n(&completed_polls,__ATOMIC_RELAXED);
    *error = state == 3 ? native.status.error : 0;
    return state;
}

void plr_usb_write(const char *str, int length)
{
    if (length > 0 && __atomic_load_n(&usb_state, __ATOMIC_RELAXED) != 3)
        (void)backlog_write(str, (size_t)length);
}

void plr_usb_summary(void)
{
    unsigned state = __atomic_load_n(&usb_state, __ATOMIC_ACQUIRE);
    if (state < 2) {
        printf("PLR USB worker=%u\n",state);
        return;
    }
    printf("PLR USB phase=%u err=%u q=%u dom=%u/%u host=%u enq=%uKiB\n",
           native.status.phase,native.status.error,native.status.qcom_result,
           native.status.domain_result,native.status.domain_stage,
           __atomic_load_n(&host_ready,__ATOMIC_RELAXED),
           __atomic_load_n(&queued_kib,__ATOMIC_RELAXED));
    if (state == 3) {
        unsigned off = 0;
        for (unsigned i=0;i<5;i++) off |= (snapshot.gcc_cbcr[i]>>31)<<i;
        printf("  off=%x cfg=%x id=%x ctl=%x sts=%x core=%d\n",off,
            snapshot.gcc_cfg_gdscr,snapshot.gsnpsid,snapshot.dctl,snapshot.dsts,native.status.core_result);
        if (native.status.core_result) {
            uint32_t event = 0;
            dwc3_failure_state(native.core, NULL, &event);
            printf("  event=%x trace=%u a=%x b=%x\n", event, native.status.last_trace,
                native.status.trace_a, native.status.trace_b);
        }
    }
}

/* The worker and final restart loop serialize through the same try-lock.
 * No register access from console producers, user tasks or secondary CPUs. */
static int poll_owned(void)
{
    native.deadline_expired=0;
    native.deadline=counter()+native.status.counter_frequency/500;
    native.deadline_active=1;
    int events=dwc3_poll(native.core,64);
    native.deadline_active=0;
    if (events < 0 || native.status.io_failed) {
        /* Leave the existing mapping and pinned pages alone on failure. */
        fail(native.deadline_expired ? QCOM_USB_DEBUG_DEADLINE_EXPIRED :
             QCOM_USB_DEBUG_CORE_POLL_FAILED,events);
        __atomic_store_n(&usb_state,3u,__ATOMIC_RELEASE);
        return 0;
    }
    __atomic_store_n(&host_ready,(unsigned)dwc3_ready(native.core),__ATOMIC_RELAXED);
    __atomic_fetch_add(&completed_polls,1u,__ATOMIC_RELAXED);
    return 1;
}

int plr_usb_console_attached(void)
{
    return __atomic_load_n(&usb_state,__ATOMIC_ACQUIRE)==2 &&
           __atomic_load_n(&host_ready,__ATOMIC_RELAXED);
}

/* The debugger can suspend the sole USB worker. Send one complete reason
 * before the stackshot, without waiting for that worker, allocating memory,
 * changing the DMA mapping or touching the console backlog. In-flight IN
 * bytes always go first. Never take over an already active controller. */
void plr_usb_panic(const char *reason, size_t len)
{
    static const char header[]="\nPLR FIRST ";
    uint64_t flags;
    if (!len || len>511 || !plr_usb_console_attached() || !acquire(&flags)) return;
    const uint64_t start=counter(), budget=native.status.counter_frequency*30ULL/1000;
    unsigned queued=0;
    for (unsigned i=0;i<4096 && counter()-start<budget;i++) {
        if (!plr_usb_console_attached() || !dwc3_ready(native.core)) break;
        if (!queued && DWC3_TX_BYTES-dwc3_queued(native.core)>=sizeof(header)+len) {
            dwc3_queue(native.core,header,sizeof(header)-1);
            dwc3_queue(native.core,reason,len);
            dwc3_queue(native.core,"\n",1);
            queued=1;
        }
        if (!poll_owned()) break;
        if (queued && !dwc3_queued(native.core)) {
            /* poll() has already armed any final zero length packet. */
            if (plr_usb_console_attached() && counter()-start<budget) (void)poll_owned();
            break;
        }
    }
    release(flags);
}

static int service_once(void)
{
    uint64_t flags;
    if (__atomic_load_n(&usb_state,__ATOMIC_ACQUIRE)!=2) return 0;
    if (!acquire(&flags)) return 1;
    if (__atomic_load_n(&usb_state,__ATOMIC_RELAXED)!=2) {
        release(flags);
        return 0;
    }
    backlog_drain_owned();
    loss_notice_owned();
    if (!poll_owned()) {
        release(flags);
        return 0;
    }
    __atomic_store_n(&queued_kib,(unsigned)(usb_log_replayed>>10),__ATOMIC_RELAXED);
    release(flags);
    return 1;
}

void plr_usb_poll_stop(void)
{
    (void)service_once();
}

/* No consumer exists before this worker. The early FIFO therefore starts
 * at zero even when it is full and head has wrapped. Only the CPU backlog
 * grows here. The translated 32 KiB DMA arena stays wired and unchanged. */
static void grow_backlog(void)
{
    const size_t capacity=1024u*1024u;
    uint8_t *p=kalloc_data(capacity,Z_WAITOK);
    if (!p) return;
    struct soc_usb_buffer *b=&usb_log_buffer;
    uint64_t flags;
    __asm__ volatile("mrs %0, daif\nmsr daifset, #3" : "=r"(flags) :: "memory");
    if (!__atomic_exchange_n(&b->busy,1u,__ATOMIC_ACQUIRE)) {
        for (size_t i=0;i<b->used;i++) p[i]=b->data[i];
        b->data=p;
        b->head=b->used;
        b->capacity=capacity;
        __atomic_store_n(&b->busy,0u,__ATOMIC_RELEASE);
        p=NULL;
    }
    __asm__ volatile("msr daif, %0" :: "r"(flags) : "memory");
    if (p) kfree_data(p,capacity);
}

static void plr_usb_worker(void *param, wait_result_t result)
{
    processor_t primary=cpu_to_processor(master_cpu);
    if (primary != PROCESSOR_NULL) {
        thread_bind(primary);
        thread_block(THREAD_CONTINUE_NULL);
        grow_backlog();
        if (cpu_number()==master_cpu && plr_init_owned()) {
            __atomic_store_n(&usb_state,2u,__ATOMIC_RELEASE);
            plr_usb_summary();
            while (service_once()) {
                uint64_t until;
                clock_interval_to_deadline(__atomic_load_n(&host_ready,__ATOMIC_RELAXED) ? 4 : 1,NSEC_PER_MSEC,&until);
                if (assert_wait_deadline((event_t)&usb_state,THREAD_UNINT,until)==THREAD_WAITING)
                    thread_block(THREAD_CONTINUE_NULL);
            }
        } else if (cpu_number()!=master_cpu) {
            fail(QCOM_USB_DEBUG_ACQUIRE_REFUSED,0);
        }
        thread_bind(PROCESSOR_NULL);
    } else fail(QCOM_USB_DEBUG_ACQUIRE_REFUSED,0);
    __atomic_store_n(&usb_state,3u,__ATOMIC_RELEASE);
    plr_usb_summary();
    thread_terminate_self();
}

void plr_usb_run(void)
{
    thread_t thread=THREAD_NULL;
    unsigned expected=0;
    if (!__atomic_compare_exchange_n(&usb_state,&expected,1u,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED)) return;
    kern_return_t result=kernel_thread_start(plr_usb_worker,NULL,&thread);
    if (result==KERN_SUCCESS) thread_deallocate(thread);
    else {
        fail(QCOM_USB_DEBUG_ACQUIRE_REFUSED,result);
        __atomic_store_n(&usb_state,3u,__ATOMIC_RELEASE);
        plr_usb_summary();
    }
}
