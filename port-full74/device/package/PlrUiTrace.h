// SPDX-License-Identifier: BSD-2-Clause-Patent
// Local test build only. Keep actual formatted UI diagnostics on the host.
// Recognized names have stable IDs. Other processes carry their basename.
#pragma once
#include <dispatch/dispatch.h>
#include <mach/mach_time.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const plrUiNames[] = {
    "backboardd", "SpringBoard", "iconservicesagent", "Preferences", "cameracaptured",
    "lsd", "runningboardd", "PosterBoard", "Camera", "Measure",
    "configd", "wifid", "audiomxd", "mediaserverd", "locationd",
    "bluetoothd", "CommCenter", "VirtualAudio", "ace6t-wifi-dhcp", "coreaudiod",
    "MobilePhone", "callservicesd", "WirelessRadioManagerd", "powerd", "powerlogHelperd",
    "PerfPowerServicesExtended", "PerfPowerServices", "powerdatad", "PowerUIAgent", "batteryintelligenced",
    "voicememod", "VoiceMemos", "Compass", "arkitd", "arkitcore",
    "posterboardd", "corebrightnessd", "assetsd", "ReportCrash", "ace6t-touch-state",
    "audioclocksyncd", "mediaplaybackd",
};
enum { PLR_UI_SOURCES=sizeof plrUiNames / sizeof plrUiNames[0] };
struct PlrUiChannel {
    uint64_t input, miss, queued, sent, formatUs, maxUs, ack;
};
static struct PlrUiChannel plrUiChannels[PLR_UI_SOURCES+1];
static dispatch_queue_t plrUiQueue;
static dispatch_semaphore_t plrUiSpace, plrUiEnded;
static dispatch_source_t plrUiClock;
static mach_timebase_info_data_t plrUiTime;
static uint64_t plrUiCallbacks, plrUiUnusable, plrUiErrors, plrUiLast, plrUiEntries, plrUiUnknown, plrUiBadFormat;
static uint64_t plrUiExceptions;
static uint64_t plrUiLastDrained, plrUiLastHeartbeat;
static uint64_t plrUiBlocked, plrUiBacklogUs, plrUiSentBytes, plrUiWriteErrors;
static unsigned plrUiIndex(const char *source) {
    for (unsigned i=0; i<PLR_UI_SOURCES; ++i)
        if (!strcmp(plrUiNames[i],source)) return i;
    return PLR_UI_SOURCES;
}
static uint64_t plrUiNow(void) {
    uint64_t ticks=mach_absolute_time();
    return ((ticks/plrUiTime.denom)*plrUiTime.numer+
            (ticks%plrUiTime.denom)*plrUiTime.numer/plrUiTime.denom)/1000;
}
#define PLR_LOAD(value) __atomic_load_n(&(value),__ATOMIC_RELAXED)
#define PLR_INC(value) __atomic_fetch_add(&(value),1u,__ATOMIC_RELAXED)
#ifndef PLR_UI_PRINT
#define PLR_UI_PRINT printf
#endif
// On the serial emitter, reference only a recent, fully written literal.
// Each occurrence keeps its original PID, sequence, clocks, TID, level and
// type. Compare the bytes even on a checksum hit. No reference chains.
// A lost literal can affect at most 8 references in the next 250 ms.
enum { PLR_UI_BODY=768, PLR_UI_SLOTS=512 };
struct PlrUiLiteral {
    uint64_t at,seq;
    unsigned source,bytes,refs;
    int pid;
    uint8_t data[PLR_UI_BODY];
};
static struct PlrUiLiteral plrUiTable[PLR_UI_SLOTS];
static uint32_t plrUiAdler(const uint8_t *data,unsigned bytes) {
    // Bound of 768 bytes means the sums fit before either modulus.
    uint32_t a=1,b=0;
    for(unsigned i=0;i<bytes;i++){a+=data[i]; b+=a;}
    return ((b%65521u)<<16)|(a%65521u);
}
// End-to-end reversible framing. z counts encoded bytes, including trailing
// spaces. The largest fields still leave at least 72 bytes for a chunk.
// Variable-length headers leave more room on a typical live stream.
static void plrUiEmit(unsigned src, int pid, uint64_t n, uint32_t type, unsigned level,
                      uint64_t ticks, uint64_t tid, uint64_t stamp, const char *source,
                      const char *text, size_t length) {
    uint64_t part=0;
    bool complete=true;
    static const char hex[]="0123456789abcdef";
    size_t nameLeft=src==PLR_UI_SOURCES?strlen(source)+1:0;
    struct PlrUiLiteral *entry=NULL;
    uint8_t body[PLR_UI_BODY];
    unsigned bytesToStore=0;
    if (text && length>=12 && nameLeft<=sizeof body && length<=sizeof body-nameLeft) {
        if (nameLeft) memcpy(body,source,nameLeft);
        memcpy(body+nameLeft,text,length);
        bytesToStore=(unsigned)(length+nameLeft);
        uint32_t adler=plrUiAdler(body,bytesToStore);
        unsigned idx=((adler^(adler>>16))^(src*37u)^(unsigned)pid)%PLR_UI_SLOTS;
        entry=&plrUiTable[idx];
        if (entry->seq && entry->source==src && entry->pid==pid &&
            n>entry->seq && n-entry->seq<=256 && stamp>=entry->at &&
            stamp-entry->at<=250000 && entry->refs<8 &&
            entry->bytes==bytesToStore && !memcmp(entry->data,body,bytesToStore)) {
            char ref[240];
            int len=snprintf(ref,sizeof ref,
                "FXUI v3 src=%u pid=%d n=%llu %llx %x %llx %llx %x %llu %llx %08x\n",
                src+1,pid,(unsigned long long)n,(unsigned long long)stamp,type,
                (unsigned long long)ticks,(unsigned long long)tid,level,
                (unsigned long long)entry->seq,(unsigned long long)entry->at,adler);
            if (len>0 && (size_t)len<sizeof ref) {
                int sent=PLR_UI_PRINT("%s",ref);
                if (sent>0) plrUiSentBytes+=(uint64_t)sent;
                if (sent!=len) { ++plrUiWriteErrors; entry->seq=0; }
                else { ++plrUiChannels[src].sent; ++entry->refs; }
                return;
            }
        }
    }
    const unsigned char *cursor=(const unsigned char *)text;
    for (;;) {
        char frame[255];
        int k=snprintf(frame,sizeof frame,
            "FXUI v2 us=%llu src=%u pid=%d n=%llu type=%x mt=%llx tid=%llx lv=%x i=%llu end=0 z=00 ",
            (unsigned long long)stamp,src+1,pid,(unsigned long long)n,type,
            (unsigned long long)ticks,(unsigned long long)tid,level,(unsigned long long)part++);
        if (k<12 || (size_t)k+72>=sizeof frame) { ++plrUiWriteErrors; return; }
        char *chunk=frame+k;
        size_t used=0, cap=sizeof(frame)-1-(size_t)k;
        while (nameLeft || length) {
            unsigned char c=nameLeft?(unsigned char)*source:*cursor;
            if (c<32 || c>126 || c=='\\' || c=='(') {
                if (used+4>cap) break;
                chunk[used++]='\\'; chunk[used++]='x';
                chunk[used++]=hex[c>>4]; chunk[used++]=hex[c&15];
            } else {
                if (used==cap) break;
                chunk[used++]=(char)c;
            }
            if (nameLeft) { ++source; --nameLeft; }
            else { ++cursor; --length; }
        }
        bool last=!nameLeft && !length;
        chunk[-7]=last?(text?'1':'2'):'0'; // 2 means formatter unavailable
        chunk[-3]=hex[used>>4]; chunk[-2]=hex[used&15];
        chunk[used]=0;
        int bytes=PLR_UI_PRINT("%s\n",frame);
        if (bytes<0 || (size_t)bytes!=(size_t)k+used+1) {
            complete=false;
            ++plrUiWriteErrors;
        }
        if (bytes>0) plrUiSentBytes+=(uint64_t)bytes;
        if (last) break;
    }
    if (complete) {
        ++plrUiChannels[src].sent;
        if (entry) {
            entry->at=stamp; entry->seq=n; entry->pid=pid;
            entry->source=src; entry->refs=0; entry->bytes=bytesToStore;
            memcpy(entry->data,body,bytesToStore);
        }
    }
}
static uint64_t plrUiArrival(bool missing,int error) {
    uint64_t us=plrUiNow();
    PLR_INC(plrUiCallbacks);
    if (error) PLR_INC(plrUiErrors);
    if (missing) PLR_INC(plrUiUnusable);
    __atomic_store_n(&plrUiLast,us,__ATOMIC_RELAXED);
    return us;
}
static void plrUiFormat(unsigned src, bool missing, uint64_t stamp) {
    struct PlrUiChannel *ch=&plrUiChannels[src];
    PLR_INC(ch->input);
    if (missing) { PLR_INC(ch->miss); PLR_INC(plrUiBadFormat); }
    uint64_t now=plrUiNow(), took=now>=stamp?now-stamp:0;
    __atomic_fetch_add(&ch->formatUs,took,__ATOMIC_RELAXED);
    uint64_t peak=PLR_LOAD(ch->maxUs);
    while (took>peak && !__atomic_compare_exchange_n(&ch->maxUs,&peak,took,true,
            __ATOMIC_RELAXED,__ATOMIC_RELAXED)) {}
}
static void plrUiStreamState(uint32_t event,int error) {
    uint64_t now=plrUiNow();
    dispatch_async(plrUiQueue,^{
        PLR_UI_PRINT("PLR uievent v1 us=%llu event=%u error=%u\n",
            (unsigned long long)now,event,(unsigned)error);
        if (event==2 || event==3 || error) dispatch_semaphore_signal(plrUiEnded);
    });
}
static void plrUiHeartbeat(void) {
    uint64_t now=plrUiNow();
    uint64_t before=mach_absolute_time(), continuous=mach_continuous_time(), after=mach_absolute_time();
    PLR_UI_PRINT("PLR uiclock v1 us=%llu before=%llu continuous=%llu after=%llu numer=%u denom=%u\n",
        (unsigned long long)now,(unsigned long long)before,(unsigned long long)continuous,
        (unsigned long long)after,plrUiTime.numer,plrUiTime.denom);
    PLR_UI_PRINT("PLR uistream v1 us=%llu callbacks=%llu errors=%llu missing=%llu last_us=%llu\n",
        (unsigned long long)now,(unsigned long long)PLR_LOAD(plrUiCallbacks),
        (unsigned long long)PLR_LOAD(plrUiErrors),(unsigned long long)PLR_LOAD(plrUiUnusable),
        (unsigned long long)PLR_LOAD(plrUiLast));
    PLR_UI_PRINT("PLR uiflow v1 us=%llu entries=%llu no_path=%llu format_failed=%llu exceptions=%llu blocked=%llu peak_us=%llu bytes=%llu write_errors=%llu\n",
        (unsigned long long)now,(unsigned long long)PLR_LOAD(plrUiEntries),
        (unsigned long long)PLR_LOAD(plrUiUnknown),(unsigned long long)PLR_LOAD(plrUiBadFormat),
        (unsigned long long)PLR_LOAD(plrUiExceptions),(unsigned long long)PLR_LOAD(plrUiBlocked),(unsigned long long)plrUiBacklogUs,
        (unsigned long long)plrUiSentBytes,(unsigned long long)plrUiWriteErrors);
    for (unsigned i=0;i<=PLR_UI_SOURCES;++i) {
        struct PlrUiChannel *ch=&plrUiChannels[i];
        PLR_UI_PRINT("PLR uistat v2 us=%llu src=%u input=%llu miss=%llu queued=%llu attempts=%llu sent=%llu format_us=%llu peak_us=%llu\n",
            (unsigned long long)now,i+1,(unsigned long long)PLR_LOAD(ch->input),(unsigned long long)PLR_LOAD(ch->miss),
            (unsigned long long)PLR_LOAD(ch->queued),(unsigned long long)ch->ack,(unsigned long long)ch->sent,
            (unsigned long long)PLR_LOAD(ch->formatUs),(unsigned long long)PLR_LOAD(ch->maxUs));
    }
    __atomic_store_n(&plrUiLastHeartbeat, now, __ATOMIC_RELAXED);
}
static bool plrUiStart(void) {
    if (mach_timebase_info(&plrUiTime) || !plrUiTime.denom || !plrUiTime.numer) return false;
    plrUiQueue=dispatch_queue_create("org.unixnu.ui.trace",
        dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_UTILITY, 0));
    plrUiSpace=dispatch_semaphore_create(512);
    plrUiEnded=dispatch_semaphore_create(0);
    if (!plrUiQueue || !plrUiSpace || !plrUiEnded) return false;
    plrUiClock=dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER,0,0,plrUiQueue);
    if (!plrUiClock) return false;
    dispatch_source_set_timer(plrUiClock,dispatch_time(DISPATCH_TIME_NOW,15LL*NSEC_PER_SEC),
                              30LL*NSEC_PER_SEC,2LL*NSEC_PER_SEC);
    dispatch_source_set_event_handler(plrUiClock, ^{ plrUiHeartbeat(); });
    dispatch_resume(plrUiClock);
    return true;
}
// Own the malloc'd string returned by os_log_copy_formatted_message. Bound
// queued work with backpressure, never by dropping messages at the producer.
static void plrUiDispatch(unsigned src, const char *name, int pid, uint32_t type, unsigned level,
                          uint64_t ticks, uint64_t tid, const char *text, size_t length, char *owned, uint64_t us) {
    struct PlrUiChannel *ch=&plrUiChannels[src];
    if (dispatch_semaphore_wait(plrUiSpace,DISPATCH_TIME_NOW)) {
        PLR_INC(plrUiBlocked);
        dispatch_semaphore_wait(plrUiSpace,DISPATCH_TIME_FOREVER);
    }
    PLR_INC(ch->queued);
    char *copy=src==PLR_UI_SOURCES?strdup(name):NULL;
    // If even the basename cannot be allocated, the entry pointer remains
    // valid only until callback return. Drain on the same serial queue.
    bool sync=(src==PLR_UI_SOURCES && !copy) || (text && !owned);
    const char *label=copy?copy:(sync?name:"");
    void (^writeEntry)(void)=^{
        uint64_t started=plrUiNow();
        if (started>us && started-us>plrUiBacklogUs) plrUiBacklogUs=started-us;
        plrUiEmit(src,pid,++ch->ack,type,level,ticks,tid,us,label,text,length);
        __atomic_store_n(&plrUiLastDrained, started, __ATOMIC_RELAXED);
        free(copy);
        free(owned);
        dispatch_semaphore_signal(plrUiSpace);
    };
    if (sync) dispatch_sync(plrUiQueue,writeEntry);
    else dispatch_async(plrUiQueue,writeEntry);
}
