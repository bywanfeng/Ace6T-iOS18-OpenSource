/* SPDX-License-Identifier: MIT
 * PLR110 log-only integration, QcomXnuUsbDebug and UniXNU-nuwa (Darwin 24).
 * The firmware controller and firmware DMA buffers are never reused.
 */
#include <kern/thread.h>
#include <kern/kalloc.h>
#include <kern/counter.h>
#include <kern/processor.h>
#include <kern/clock.h>
#include <kern/sched_prim.h>
#include <kern/misc_protos.h>
#include "QcomUsbBuffer.h"

/* PLR USB CPU queue. Producers retain the upstream nonblocking try-lock.
 * A single consumer owns tail under usb_busy and never takes the producer
 * lock. The allocation is fixed before the first consumer can run. Publish
 * complete writes via used, and only release bytes after the sink has copied
 * them. Both sides use atomic RMW so an overlapping commit cannot be lost.
 * A stale count can only underestimate available space or readable data. */
static size_t plr_backlog_append(struct soc_usb_buffer *b, const void *bytes, size_t count)
{
    const uint8_t *p=bytes;
    if (!p || !count) return 0;
    if (__atomic_exchange_n(&b->busy,1u,__ATOMIC_ACQUIRE)) {
        __atomic_fetch_add(&b->contended,count,__ATOMIC_RELAXED);
        return 0;
    }
    const size_t used=__atomic_load_n(&b->used,__ATOMIC_ACQUIRE);
    size_t n=count<SOC_USB_LOG_WRITE_BUDGET ? count : SOC_USB_LOG_WRITE_BUDGET;
    if (used>=b->capacity || b->head>=b->capacity) n=0;
    else if (n>b->capacity-used) n=b->capacity-used;
    if (n) {
        size_t first=b->capacity-b->head;
        if (first>n) first=n;
        for (size_t i=0;i<first;i++) b->data[b->head+i]=p[i];
        for (size_t i=first;i<n;i++) b->data[i-first]=p[i];
        b->head+=n;
        if (b->head>=b->capacity) b->head-=b->capacity;
        size_t level=__atomic_add_fetch(&b->used,n,__ATOMIC_RELEASE);
        if (level>__atomic_load_n(&b->high_water,__ATOMIC_RELAXED))
            __atomic_store_n(&b->high_water,level,__ATOMIC_RELAXED);
        __atomic_fetch_add(&b->accepted,n,__ATOMIC_RELAXED);
    }
    if (n!=count) __atomic_fetch_add(&b->overflow,count-n,__ATOMIC_RELAXED);
    __atomic_store_n(&b->busy,0u,__ATOMIC_RELEASE);
    return n;
}

static size_t plr_backlog_consume(struct soc_usb_buffer *b, soc_usb_buffer_sink sink,
                                  void *cookie, size_t budget)
{
    size_t n=__atomic_load_n(&b->used,__ATOMIC_ACQUIRE);
    if (!n || !budget || n>b->capacity || b->tail>=b->capacity) return 0;
    if (n>budget) n=budget;
    if (n>SOC_USB_LOG_DRAIN_BUDGET) n=SOC_USB_LOG_DRAIN_BUDGET;
    if (n>b->capacity-b->tail) n=b->capacity-b->tail;
    size_t accepted=sink(cookie,b->data+b->tail,n);
    if (!accepted || accepted>n) return 0;
    b->tail+=accepted;
    if (b->tail==b->capacity) b->tail=0;
    __atomic_fetch_sub(&b->used,accepted,__ATOMIC_RELEASE);
    return accepted;
}

/* Sample after pump. One IN transfer can be in flight. Poll sooner if more
 * data is waiting than one transfer can carry. A full, stalled TX queue
 * backs off until a completion restores space. Never spin on the endpoint. */
static unsigned plr_usb_interval_ms(unsigned ready, size_t pending, size_t tx, size_t tx_capacity)
{
    if (!ready || tx>=tx_capacity) return 4;
    return pending>=SOC_USB_LOG_DRAIN_BUDGET || tx>SOC_USB_LOG_DRAIN_BUDGET-pending ? 1 : 4;
}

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

/* The controller owner can publish cumulative loss at a line boundary even
 * when the CPU queue never drains. No calls into the console or producer.
 * A missing newline defers the notice, never a byte of the original text. */
static struct plr_usb_notice_state {
    uint64_t loss_at, queue_at;
    unsigned at_lf, pressure, seen_queue;
} plr_notice;

static size_t plr_drain_sink(void *cookie, const void *bytes, size_t count)
{
    const uint8_t *p=bytes;
    const size_t limit=*(const size_t *)cookie;
    if (limit) {
        /* At most one 4096-byte segment, only when a notice is due. The
         * unconsumed suffix stays in the FIFO for the remaining budget. */
        for (size_t i=count<limit?count:limit;i;i--) {
            if (p[i-1]=='\n') { count=i; break; }
        }
    }
    const size_t n=dwc3_queue(native.core,bytes,count);
    if (n && n<=count) plr_notice.at_lf=(p[n-1]=='\n');
    return n;
}

static void backlog_drain_owned(void)
{
    struct soc_usb_buffer *b=&usb_log_buffer;
    size_t room=DWC3_TX_BYTES-dwc3_queued(native.core);
    if (!room) return;
    const size_t pending=__atomic_load_n(&b->used,__ATOMIC_ACQUIRE);
    size_t budget=pending<SOC_USB_LOG_DRAIN_BUDGET?pending:SOC_USB_LOG_DRAIN_BUDGET;
    const uint64_t overflow=__atomic_load_n(&b->overflow,__ATOMIC_RELAXED);
    const uint64_t contention=__atomic_load_n(&b->contended,__ATOMIC_RELAXED);
    const uint64_t transport=dwc3_dropped(native.core);
    const uint64_t loss=overflow+contention+transport;
    unsigned changed=(loss!=usb_log_loss_reported);
    unsigned pressure=(pending>=b->capacity/2 || plr_notice.pressure);
    size_t limit=0;
    /* Reserve for all six fields even at 20 decimal digits each. */
    char text[224];
    if ((changed || pressure) && room>sizeof text && native.status.counter_frequency) {
        const uint64_t now=counter(), hz=native.status.counter_frequency;
        if (usb_log_loss_reported && now-plr_notice.loss_at<hz) changed=0;
        if (plr_notice.seen_queue && (now-plr_notice.queue_at)/hz<5) pressure=0;
        if (changed || pressure) {
            if (!plr_notice.at_lf) {
                limit=room-sizeof text;
                size_t n=plr_backlog_consume(b,plr_drain_sink,&limit,room<budget?room:budget);
                usb_log_replayed+=n;
                room-=n;
                budget-=n;
            }
            if (plr_notice.at_lf) {
                char *p=text;
                if (changed) {
                    p=append_text(p,"QCOM USB LOSS overflow=");
                    p=append_decimal(p,overflow);
                    p=append_text(p," contention=");
                    p=append_decimal(p,contention);
                    p=append_text(p," transport=");
                    p=append_decimal(p,transport);
                    *p++='\n';
                }
                if (pressure) {
                    size_t peak=__atomic_load_n(&b->high_water,__ATOMIC_RELAXED);
                    p=append_text(p,"PLR usbq v1 pending=");
                    p=append_decimal(p,pending);
                    p=append_text(p," peak=");
                    p=append_decimal(p, peak>pending?peak:pending);
                    p=append_text(p," capacity=");
                    p=append_decimal(p,b->capacity);
                    *p++='\n';
                }
                const size_t n=(size_t)(p-text);
                /* DWC3 is single-owner. Its only partial-write condition is
                 * insufficient TX space, so check the full batch first. */
                if (room>=n && dwc3_queue(native.core,text,n)==n) {
                    room-=n;
                    if (changed) {
                        usb_log_loss_reported=loss;
                        plr_notice.loss_at=now;
                    }
                    if (pressure) {
                        plr_notice.seen_queue=1;
                        plr_notice.pressure=pending>b->capacity/4;
                        plr_notice.queue_at=now;
                    }
                }
            }
        }
    }
    /* A notice may split one producer segment. Complete its suffix and one
     * possible ring wrap now, within the SAME transfer budget. */
    limit=0;
    if (budget>room) budget=room;
    for (unsigned i=0;i<2 && budget;i++) {
        size_t n=plr_backlog_consume(b,plr_drain_sink,&limit,budget);
        if (!n) break;
        usb_log_replayed+=n;
        budget-=n;
    }
}

/* Return zero on terminal failure, otherwise the delay to the next service. */
static unsigned service_once(void)
{
    uint64_t flags;
    if (__atomic_load_n(&usb_state,__ATOMIC_ACQUIRE)!=2) return 0;
    if (!acquire(&flags)) return 4;
    if (__atomic_load_n(&usb_state,__ATOMIC_RELAXED)!=2) {
        release(flags);
        return 0;
    }
    backlog_drain_owned();
    if (!poll_owned()) {
        release(flags);
        return 0;
    }
    __atomic_store_n(&queued_kib,(unsigned)(usb_log_replayed>>10),__ATOMIC_RELAXED);
    unsigned delay=plr_usb_interval_ms(__atomic_load_n(&host_ready,__ATOMIC_RELAXED),
        soc_usb_buffer_pending(&usb_log_buffer),dwc3_queued(native.core),DWC3_TX_BYTES);
    release(flags);
    return delay;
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
    /* The R61 CPU fifo reached its 1 MiB high-water mark during UI
     * bursts. Retry with the old size before retaining the boot buffer.
     * No producer allocates, waits for space or touches USB DMA here. */
    size_t capacity=4u*1024u*1024u;
    uint8_t *p=kalloc_data(capacity,Z_WAITOK);
    if (!p) {
        capacity=1024u*1024u;
        p=kalloc_data(capacity,Z_WAITOK);
    }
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

// Same backing counters as 22G100 kern_sysctl.c. Independent of the
// userspace logging subscription. Never called by a producer or in panic.
SCALABLE_COUNTER_DECLARE(oslog_s_dropped_msgcount);
SCALABLE_COUNTER_DECLARE(oslog_p_dropped_msgcount);
SCALABLE_COUNTER_DECLARE(oslog_msgbuf_dropped_msgcount);
SCALABLE_COUNTER_DECLARE(oslog_s_streamed_msgcount);

static void plr_osloss(void)
{
    static uint64_t due;
    const uint64_t tick=mach_absolute_time();
    if (tick<due) return;
    clock_interval_to_deadline(30,NSEC_PER_SEC,&due);
    uint64_t ns=0;
    absolutetime_to_nanoseconds(tick,&ns);
    char row[192];
    int n=snprintf(row,sizeof row,
        "PLR osloss v1 us=%llu stream=%llu persistent=%llu msgbuf=%llu streamed=%llu\n",
        (unsigned long long)(ns/1000),
        (unsigned long long)counter_load(&oslog_s_dropped_msgcount),
        (unsigned long long)counter_load(&oslog_p_dropped_msgcount),
        (unsigned long long)counter_load(&oslog_msgbuf_dropped_msgcount),
        (unsigned long long)counter_load(&oslog_s_streamed_msgcount));
    if (n>0 && (size_t)n<sizeof row) plr_usb_write(row,n);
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
            unsigned delay;
            while ((delay=service_once())!=0) {
                plr_osloss();
                uint64_t until;
                clock_interval_to_deadline(delay,NSEC_PER_MSEC,&until);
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
