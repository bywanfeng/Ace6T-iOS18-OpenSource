// SPDX-License-Identifier: MIT
// The queue and worker step come from PlrUsbLog.c verbatim. All hardware,
// deadlines and the completion stream below use synthetic in-memory state.
#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "queue.inc"

#define DWC3_TX_BYTES 16384u
enum { IN_BYTES=4096, FIFO_BYTES=1024*1024, WRITES=8192 };
_Static_assert(IN_BYTES==SOC_USB_LOG_DRAIN_BUDGET,"simulated endpoint size");
static unsigned usb_state, host_ready, queued_kib;
static struct soc_usb_buffer usb_log_buffer;
static uint64_t usb_log_replayed, usb_log_loss_reported;
static unsigned lock_held, refused, fail_poll, interrupted, polls, releases;
static size_t queued, flight, completed;
static struct { unsigned core; struct { uint64_t counter_frequency; } status; } native;
static uint64_t ticks, transport_loss;
static uint64_t counter(void) { assert(lock_held); return ticks; }
static uint64_t dwc3_dropped(unsigned core) { assert(lock_held && core==native.core); return transport_loss; }
static void observe(const void *,size_t);
static int acquire(uint64_t *flags) {
    assert(!lock_held);
    if (refused) return 0;
    *flags=9;
    lock_held=1;
    if (interrupted) usb_state=3;
    return 1;
}
static void release(uint64_t flags) {
    assert(lock_held && flags==9);
    lock_held=0;
    releases++;
}
static size_t dwc3_queued(unsigned core) {
    assert(lock_held && core==native.core);
    return queued;
}
static size_t dwc3_queue(unsigned core,const void *bytes,size_t n) {
    assert(core==native.core && lock_held && bytes && n && n<=IN_BYTES && queued+n<=DWC3_TX_BYTES);
    observe(bytes,n);
    queued+=n;
    return n;
}
static int poll_owned(void) {
    assert(lock_held && flight<=queued && flight<=IN_BYTES);
    ++polls;
    if (fail_poll) {usb_state=3; return 0;}
    if (host_ready) {
        queued-=flight;
        completed+=flight;
        flight=queued<IN_BYTES ? queued : IN_BYTES;
    } else {
        flight=0;
    }
    return 1;
}
#include "service.inc"

static uint8_t fifo[FIFO_BYTES];
static uint8_t mirror[12u*1024u*1024u];
static size_t admitted, replayed, notice_bytes;
static unsigned inspect, reports, pressure_reports;
static uint64_t last_loss, last_queue, latest_drop;
static size_t latest_pending;

/* The byte oracle tracks accepted producer data independently from the
 * controller. Verify that each direct notification starts at LF, ends at
 * LF, matches the sampled counters and respects both rate limits. */
static void observe(const void *ptr,size_t size) {
    if (!inspect) return;
    const char *bytes=ptr;
    if ((uintptr_t)ptr-(uintptr_t)fifo<sizeof fifo) {
        assert(replayed+size<=admitted && !memcmp(mirror+replayed,bytes,size));
        replayed+=size;
        return;
    }
    assert(replayed && mirror[replayed-1]=='\n' && bytes[size-1]=='\n' && size<=224);
    notice_bytes+=size;
    for (size_t pos=0;pos<size;) {
        const char *end=memchr(bytes+pos,'\n',size-pos);
        assert(end);
        size_t len=(size_t)(end-(bytes+pos));
        char text[225];
        memcpy(text,bytes+pos,len);
        text[len]=0;
        int consumed=0;
        unsigned long long overflow,contention,transport;
        size_t pending,peak,capacity;
        if (sscanf(text,"QCOM USB LOSS overflow=%llu contention=%llu transport=%llu%n",
                    &overflow,&contention,&transport,&consumed)==3) {
            assert(!reports || ticks-last_loss>=native.status.counter_frequency);
            assert(overflow==usb_log_buffer.overflow && contention==usb_log_buffer.contended &&
                   transport==transport_loss);
            assert(overflow+contention+transport>latest_drop);
            latest_drop=overflow+contention+transport;
            last_loss=ticks;
            ++reports;
        } else {
            assert(sscanf(text,"PLR usbq v1 pending=%zu peak=%zu capacity=%zu%n",
                          &pending,&peak,&capacity,&consumed)==3);
            assert(!pressure_reports || ticks-last_queue>=native.status.counter_frequency*5);
            assert(pending<=peak && peak==usb_log_buffer.high_water && peak<=capacity &&
                   capacity==usb_log_buffer.capacity);
            latest_pending=pending;
            last_queue=ticks;
            ++pressure_reports;
        }
        assert(consumed>0 && (size_t)consumed==len);
        pos+=len+1;
    }
}

static void reset(void) {
    usb_state=2;
    host_ready=1;
    lock_held=refused=fail_poll=interrupted=polls=releases=queued_kib=0;
    queued=flight=completed=usb_log_replayed=0;
    usb_log_buffer=(struct soc_usb_buffer){.data=fifo,.capacity=sizeof(fifo)};
    native.status.counter_frequency=1000;
    plr_notice=(struct plr_usb_notice_state){0};
    usb_log_loss_reported=transport_loss=ticks=0;
    inspect=reports=pressure_reports=0;
    admitted=replayed=latest_pending=notice_bytes=0;
    last_loss=last_queue=latest_drop=0;
}
static void submit_bytes(const void *data,size_t size) {
    size_t accepted=plr_backlog_append(&usb_log_buffer,data,size);
    assert(admitted+accepted<=sizeof mirror);
    memcpy(mirror+admitted,data,accepted);
    admitted+=accepted;
}
static void drain_bytes(size_t free_bytes) {
    assert(free_bytes<=DWC3_TX_BYTES);
    lock_held=1;
    queued=DWC3_TX_BYTES-free_bytes;
    size_t previous=replayed;
    backlog_drain_owned();
    assert(usb_log_replayed==replayed && replayed-previous<=IN_BYTES);
    queued=lock_held=0;
}
static void deferred_notice(void) {
    reset();
    inspect=1;
    usb_log_buffer.capacity=16384;
    usb_log_buffer.tail=usb_log_buffer.head=usb_log_buffer.capacity-2;
    transport_loss=7;
    submit_bytes("abcd\r",5);
    drain_bytes(0);
    assert(!reports && !replayed);
    drain_bytes(4096);
    assert(!reports && replayed==5);  // CR alone is not an insertion point
    submit_bytes("\nworld",6);
    drain_bytes(4096);
    assert(reports==1 && replayed==11 && latest_drop==7);
    usb_log_buffer.contended=1;
    ticks=500;
    drain_bytes(4096);
    assert(reports==1 && replayed==11);
    ticks=1000;
    drain_bytes(4096);
    assert(reports==1);  // idle but no LF yet
    submit_bytes("\n",1);
    drain_bytes(1);
    assert(reports==1 && replayed==admitted);  // no room, data still drains
    drain_bytes(4096);
    assert(reports==2 && latest_drop==8);
    ticks+=3000;
    drain_bytes(4096);
    assert(reports==2 && !pressure_reports);
    puts("PASS pending loss survives partial lines, split CRLF, ring wrap and TX pressure");
}

static void sustained_notice(size_t room) {
    reset();
    inspect=1;
    uint8_t line[255];
    memset(line,'z',sizeof line);
    line[253]='\r';
    line[254]='\n';
    for (unsigned i=0;i<2000;i++) {
        ticks+=5;
        for (unsigned j=0;j<20;j++) {
            line[0]=(uint8_t)('A'+j);
            line[1]=(uint8_t)('0'+i%10);
            submit_bytes(line,sizeof line);
        }
        drain_bytes(room);
    }
    assert(usb_log_buffer.used && usb_log_buffer.overflow && latest_drop);
    assert(pressure_reports>=2 && latest_pending>=FIFO_BYTES/2);
    assert(reports && reports<=10 && pressure_reports<=2);
    size_t base_loss=2000u*20u*sizeof line-1999u*IN_BYTES-FIFO_BYTES;
    assert(usb_log_buffer.overflow==base_loss+(room==IN_BYTES ? notice_bytes:0));
    printf("MODEL sustained tx_room=%zu pending=%zu lost=%llu notices=%u pressure=%u wire_bytes=%zu\n",
           room,usb_log_buffer.used,(unsigned long long)usb_log_buffer.overflow,
           reports,pressure_reports,notice_bytes);
    for (unsigned i=0;i<400 && usb_log_buffer.used;i++) drain_bytes(4096);
    assert(!usb_log_buffer.used && replayed==admitted);
    assert(admitted+usb_log_buffer.overflow==2000u*20u*sizeof line);
    submit_bytes("\n",1);
    drain_bytes(4096);
    ticks+=5000;
    drain_bytes(4096);
    assert(replayed==admitted && latest_drop==usb_log_buffer.overflow);
    assert(pressure_reports==3 && latest_pending==0);
    ticks+=6000;
    drain_bytes(4096);
    assert(pressure_reports==3);
    puts("PASS pressure and cumulative loss before drain, exact admitted bytes and one recovery");
}
static void intervals(void) {
    assert(plr_usb_interval_ms(0,SIZE_MAX,1,DWC3_TX_BYTES)==4);
    assert(plr_usb_interval_ms(1,0,0,DWC3_TX_BYTES)==4);
    assert(plr_usb_interval_ms(1,IN_BYTES-1,1,DWC3_TX_BYTES)==4);
    assert(plr_usb_interval_ms(1,IN_BYTES,0,DWC3_TX_BYTES)==1);
    assert(plr_usb_interval_ms(1,1,IN_BYTES,DWC3_TX_BYTES)==1);
    assert(plr_usb_interval_ms(1,0,IN_BYTES+1,DWC3_TX_BYTES)==1);
    assert(plr_usb_interval_ms(1,SIZE_MAX,0,DWC3_TX_BYTES)==1);
    assert(plr_usb_interval_ms(1,IN_BYTES,DWC3_TX_BYTES,DWC3_TX_BYTES)==4);
    reset();
    assert(service_once()==4 && polls==1 && releases==1 && !lock_held);
    refused=1;
    assert(service_once()==4 && polls==1 && releases==1 && !lock_held);
    refused=0;interrupted=1;
    assert(!service_once() && polls==1 && releases==2 && !lock_held);
    reset();
    fail_poll=1;
    assert(!service_once() && usb_state==3 && polls==1 && releases==1 && !lock_held);
    assert(!service_once() && polls==1 && releases==1);
}

struct receiver { size_t bytes,limit; uint8_t *data; };
static size_t partial(void *cookie,const void *data,size_t n) {
    struct receiver *r=cookie;
    if (r->limit==SIZE_MAX) return n+1;
    if (n>r->limit) n=r->limit;
    memcpy(r->data+r->bytes,data,n);
    r->bytes+=n;
    return n;
}
static void boundaries(void) {
    uint8_t bytes[37],mirror[64],data[64];
    for (unsigned i=0;i<sizeof(data);i++) data[i]=(uint8_t)i;
    struct soc_usb_buffer b={.data=bytes,.capacity=sizeof(bytes)};
    struct receiver r={.data=mirror};
    assert(!plr_backlog_append(&b,NULL,5) && !plr_backlog_append(&b,data,0));
    assert(!plr_backlog_consume(&b,partial,&r,5));
    assert(plr_backlog_append(&b,data,40)==37 && b.head==0 && b.overflow==3);
    assert(!plr_backlog_append(&b,data,1) && b.overflow==4);
    assert(!plr_backlog_consume(&b,partial,&r,5) && b.used==37);
    r.limit=SIZE_MAX;
    assert(!plr_backlog_consume(&b,partial,&r,5) && !b.tail && b.used==37);
    r.limit=17;
    assert(plr_backlog_consume(&b,partial,&r,31)==17 && b.tail==17);
    assert(plr_backlog_append(&b,data+37,8)==8 && b.head==8);
    assert(plr_backlog_consume(&b,partial,&r,9)==9 && b.tail==26);
    assert(plr_backlog_consume(&b,partial,&r,17)==11 && !b.tail);
    assert(plr_backlog_consume(&b,partial,&r,17)==8 && !b.used);
    assert(r.bytes==45 && !memcmp(mirror,data,r.bytes));
    b.head=b.tail=29;
    assert(plr_backlog_append(&b,data+45,19)==19 && b.head==11);
    assert(plr_backlog_consume(&b,partial,&r,17)==8);
    assert(plr_backlog_consume(&b,partial,&r,17)==11);
    assert(r.bytes==64 && !memcmp(mirror,data,r.bytes));
    b.busy=1;
    assert(!plr_backlog_append(&b,data,9) && b.contended==9);
    b.busy=0;
    assert(b.accepted==64 && b.high_water==37 && soc_usb_buffer_dropped(&b)==13);
    reset();
    uint8_t large[SOC_USB_LOG_WRITE_BUDGET+7]={0};
    assert(plr_backlog_append(&usb_log_buffer,large,sizeof(large))==SOC_USB_LOG_WRITE_BUDGET);
    assert(usb_log_buffer.overflow==7);
}

struct overlap {struct soc_usb_buffer *b; unsigned legacy;};
static size_t concurrent_append(void *cookie,const void *ptr,size_t n) {
    struct overlap *o=cookie;
    uint8_t chunk[80]={0};
    assert(ptr==o->b->data && n==IN_BYTES);
    for (unsigned i=0;i<16;i++) {
        size_t appended=o->legacy ? soc_usb_buffer_write(o->b,chunk,sizeof(chunk))
                                  : plr_backlog_append(o->b,chunk,sizeof(chunk));
        assert(appended==(o->legacy ? 0 : sizeof(chunk)));
    }
    return n;
}
static void contention(void) {
    uint8_t data[IN_BYTES]={0};
    for (unsigned legacy=0;legacy<=1;legacy++) {
        reset();
        struct overlap o={&usb_log_buffer,legacy};
        assert(plr_backlog_append(o.b,data,sizeof(data))==IN_BYTES);
        size_t n=legacy ? soc_usb_buffer_drain(o.b,concurrent_append,&o,IN_BYTES)
                        : plr_backlog_consume(o.b,concurrent_append,&o,IN_BYTES);
        assert(n==IN_BYTES && o.b->contended==(legacy?1280:0) && o.b->used==(legacy?0:1280));
    }
    puts("PASS forced drain overlap, 16 x 80 B producers, upstream lost 1280 B, PLR lost 0 B");
}

static uint64_t pressure(unsigned fixed,unsigned disconnected_ms) {
    reset();
    uint8_t chunk[80]={0};
    unsigned next=0,fast=0,slow=0;
    const unsigned duration_ms=2500;
    const uint64_t total=(uint64_t)duration_ms*24*sizeof(chunk);
    for (unsigned ms=0;ms<duration_ms;ms++) {
        host_ready=ms>=disconnected_ms;
        for (unsigned n=0;n<24;n++) plr_backlog_append(&usb_log_buffer,chunk,sizeof(chunk));
        if (ms==next) {
            unsigned delay=service_once();
            assert(delay==4 || (delay==1 && host_ready));
            if (fixed) delay=4;
            if (delay==4) ++slow; else ++fast;
            next+=delay;
        }
    }
    assert(!lock_held && polls==releases && slow+fast==polls);
    assert(usb_log_buffer.high_water<=FIFO_BYTES);
    assert(completed+queued+usb_log_buffer.used+usb_log_buffer.overflow==total);
    assert(fixed ? !fast : fast && slow);
    for (unsigned i=0;i<400 && (queued || usb_log_buffer.used);i++) assert(service_once());
    assert(completed==usb_log_buffer.accepted && completed+usb_log_buffer.overflow==total);
    assert(!queued && !usb_log_buffer.used && service_once()==4);
    printf("MODEL %s detached_ms=%u bytes=%llu peak=%zu overflow=%llu fast=%u slow=%u\n",
           fixed?"fixed-4ms":"adaptive",disconnected_ms,(unsigned long long)total,
           usb_log_buffer.high_water,(unsigned long long)usb_log_buffer.overflow,fast,slow);
    return usb_log_buffer.overflow;
}

// Two producers use separate byte alphabets. Retry only in this harness so
// any duplication, truncation or reordering inside the real FIFO is visible.
struct writer {unsigned tag; size_t attempted;};
static size_t consumed[2];
static size_t verify_order(void *arg,const void *ptr,size_t n) {
    (void)arg;
    const uint8_t *bytes=ptr;
    for (size_t i=0;i<n;i++) {
        unsigned tag=bytes[i]>>7;
        assert((bytes[i]&127)==(consumed[tag]&127));
        ++consumed[tag];
    }
    return n;
}
static void *producer(void *arg) {
    struct writer *w=arg;
    uint8_t chunk[80];
    for (unsigned i=0;i<WRITES;i++) {
        for (size_t j=0;j<sizeof(chunk);j++)
            chunk[j]=(uint8_t)((w->tag<<7)|((i*sizeof(chunk)+j)&127));
        size_t pos=0;
        while (pos<sizeof(chunk)) {
            w->attempted+=sizeof(chunk)-pos;
            size_t n=plr_backlog_append(&usb_log_buffer,chunk+pos,sizeof(chunk)-pos);
            if (!n) sched_yield();
            pos+=n;
        }
    }
    return NULL;
}
static void threaded(void) {
    reset();
    usb_log_buffer.capacity=8303;
    struct writer who[2]={{0,0},{1,0}};
    pthread_t threads[2];
    for (unsigned i=0;i<2;i++) assert(!pthread_create(&threads[i],NULL,producer,&who[i]));
    while (consumed[0]+consumed[1]<2*WRITES*80) {
        if (!plr_backlog_consume(&usb_log_buffer,verify_order,NULL,389)) sched_yield();
    }
    for (unsigned i=0;i<2;i++) {
        assert(!pthread_join(threads[i],NULL));
        assert(consumed[i]==WRITES*80);
    }
    assert(!usb_log_buffer.used && usb_log_buffer.high_water<=usb_log_buffer.capacity);
    assert(usb_log_buffer.accepted==consumed[0]+consumed[1]);
    assert(who[0].attempted+who[1].attempted==
           usb_log_buffer.accepted+soc_usb_buffer_dropped(&usb_log_buffer));
    puts("PASS concurrent FIFO order and exact accounting with test-only producer retries");
}
int main(void) {
    intervals();
    deferred_notice();
    sustained_notice(IN_BYTES);
    sustained_notice(DWC3_TX_BYTES);
    boundaries();
    contention();
    assert(pressure(1,0)>0);
    assert(!pressure(0,0));
    assert(!pressure(0,400));
    assert(pressure(0,800)>0); // A long disconnect cannot be lossless.
    threaded();
    return 0;
}
