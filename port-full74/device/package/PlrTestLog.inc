// SPDX-License-Identifier: BSD-2-Clause-Patent
// Local test build, D74AP / 22G100 only. The process table assigns compact
// labels. Neither the caller nor the queue makes a content selection.
#include "PlrUiTrace.h"
#include <TargetConditionals.h>
#if TARGET_OS_IOS || defined(PLR_SPACE_TEST)
#include "PlrDataSpace.h"
#endif
#include <stddef.h>
typedef char *(*PlrFormat)(void *);
typedef void (^PlrStreamEvent)(void *,uint32_t);
typedef void (*PlrEventHandler)(void *,PlrStreamEvent);
@protocol PlrActivityMessage <NSObject>
+ (id)activityEventFromStreamEntry:(fx_stream_entry *)entry;
- (NSString *)eventMessage;
@end

// LoggingSupport's decoder supplies processImagePath at +32 and the embedded
// event at +56. Its machTimestamp (+64) is a raw tick, not our callback uptime.
_Static_assert(offsetof(fx_stream_entry,word32)==32 && offsetof(fx_stream_entry,word56)==56 &&
               offsetof(fx_stream_entry,rest)==64 && sizeof(void *)==8, "22G100 LoggingSupport layout");
static void plrEntry(fx_stream_entry *entry, uint64_t us, PlrFormat logFormat,
                     PlrFormat traceFormat, Class<PlrActivityMessage> cls) {
    PLR_INC(plrUiEntries);
    const char *path=(const char *)(uintptr_t)entry->word32;
    if (!path || !*path) { PLR_INC(plrUiUnknown); path=""; }
    const char *slash=strrchr(path,'/');
    const char *name=slash?slash+1:path;
    unsigned src=plrUiIndex(name);
    uint64_t ticks=0, tid=0;
    memcpy(&ticks,entry->rest,sizeof(ticks));
    memcpy(&tid,entry->rest+8,sizeof(tid));
    uint32_t type=entry->type;
    bool trace=type==0x300, log=type==0x400 || type==0x480;
    unsigned level=(trace || log || (type & ~0xffu)==0x600) ? (entry->word56>>8)&255u : 0;
    char *owned=NULL;
    const char *text=NULL;
    size_t size=0;
    // Avoid an autoreleased event object for each hot log/trace path. Use
    // the native event factory for other entries and for fallback formatting.
    @try {
        PlrFormat fmt=log?logFormat:(trace?traceFormat:NULL);
        if (fmt) owned=fmt(&entry->word56);
        if (owned) {
            text=owned;
            size=strlen(text);
        } else if (cls) {
            id<PlrActivityMessage> event=[cls activityEventFromStreamEntry:entry];
            if ([event respondsToSelector:@selector(eventMessage)]) {
                NSString *s=[event eventMessage];
                if (s) {
                    size=[s lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
                    const char *p=[s UTF8String];
                    if (p) {
                        // The event and its bytes are valid only in this callback.
                        owned=malloc(size+1);
                        if (owned) { memcpy(owned,p,size); owned[size]=0; }
                        text=owned?owned:p;
                        plrUiFormat(src,false,us);
                        plrUiDispatch(src,name,entry->pid,type,level,ticks,tid,text,size,owned,us);
                        return;
                    }
                }
            }
        }
    } @catch (NSException *ex) {
        PLR_INC(plrUiExceptions);
    }
    // A failed formatter still leaves a numbered metadata record. It is
    // different from an actual event with an empty formatted string.
    plrUiFormat(src,!text,us);
    plrUiDispatch(src,name,entry->pid,type,level,ticks,tid,text,text?size:0,owned,us);
}

// Independent of the serial console emitter and the statfs queue. The
// process main thread was waiting forever on the stream-ended semaphore.
// A missed callback, stalled queue and suspended process have different
// signatures. Do not restart a busy or blocked emitter.
static void plrUiProgress(int fd) {
    char line[240];
    const uint64_t callbacks=PLR_LOAD(plrUiCallbacks);
    const uint64_t last=PLR_LOAD(plrUiLast), drained=PLR_LOAD(plrUiLastDrained);
    const uint64_t beat=PLR_LOAD(plrUiLastHeartbeat), blocked=PLR_LOAD(plrUiBlocked);
    int n=snprintf(line,sizeof(line),
        "PLR uimon v1 us=%llu callbacks=%llu last_us=%llu emitter_us=%llu beat_us=%llu blocked=%llu\n",
        (unsigned long long)plrUiNow(), (unsigned long long)callbacks,
        (unsigned long long)last, (unsigned long long)drained,
        (unsigned long long)beat, (unsigned long long)blocked);
    if (n<=0 || (size_t)n>=sizeof(line)) return;
    // fd 2 is the same console but does not hold stdout's stdio lock.
    ssize_t wrote;
    do { wrote=write(fd,line,(size_t)n); } while (wrote<0 && errno==EINTR);
}

// A live timer alone does not mean the subscription still works. On a
// device-wide stream, allow three complete 30 s intervals of silence. Check
// again behind any queued writes, only after all accepted entries drain.
static uint32_t plrUiInFlight;
static bool plrUiIdle(uint64_t opened, uint64_t now) {
    const uint64_t last=PLR_LOAD(plrUiLast);
    const uint64_t since=last>opened?last:opened;
    return now>=since && now-since>=90000000ull && !PLR_LOAD(plrUiInFlight);
}
static bool plrUiReopen(uint64_t opened) {
    if (!plrUiIdle(opened,plrUiNow())) return false;
    __block bool idle=false;
    dispatch_sync(plrUiQueue,^{
        const uint64_t now=plrUiNow();
        idle=plrUiIdle(opened,now);
        if (idle) {
            PLR_UI_PRINT("PLR uireopen v1 us=%llu callbacks=%llu last_us=%llu\n",
                (unsigned long long)now,(unsigned long long)PLR_LOAD(plrUiCallbacks),
                (unsigned long long)PLR_LOAD(plrUiLast));
        }
    });
    return idle && plrUiIdle(opened,plrUiNow());
}

static int plrLocalStream(void *(*forPid)(pid_t,uint32_t,fx_stream_block),
                          void (*resume)(void *), PlrFormat logFormat, PlrFormat traceFormat,
                          PlrEventHandler setEvent, Class<PlrActivityMessage> cls) {
    if (!forPid || !resume || !plrUiStart()) return 1;
    if (![(Class)cls respondsToSelector:@selector(activityEventFromStreamEntry:)]) cls=Nil;
    // 22G100 C flags. The default subscription omits INFO and DEBUG.
    void *stream=forPid(-1,0x120u,^bool(fx_stream_entry *entry,int error) {
        @autoreleasepool {
            PLR_INC(plrUiInFlight);
            uint64_t received=plrUiArrival(!entry,error);
            if (entry) plrEntry(entry,received,logFormat,traceFormat,cls);
            if (error) plrUiStreamState(0,error);
            __atomic_fetch_sub(&plrUiInFlight,1u,__ATOMIC_RELEASE);
            return true;
        }
    });
    printf("FXLOG local stream %s all=1 labels=%u flags=120 log=%u trace=%u objc=%u monitor=%u\n",
           stream?"open":"failed",(unsigned)PLR_UI_SOURCES,!!logFormat,!!traceFormat,!!cls,!!setEvent);
    if (!stream) return 1;
    if (setEvent) setEvent(stream,^(void *unused,uint32_t event){ plrUiStreamState(event,0); });
#if TARGET_OS_IOS || defined(PLR_SPACE_TEST)
    plrSpaceStart();
#endif
    const uint64_t opened=plrUiNow();
    resume(stream);
    // The job is KeepAlive on failure. Allow its queue to drain before
    // exiting on a terminal stream event, instead of sleeping through it.
    while (dispatch_semaphore_wait(plrUiEnded,
            dispatch_time(DISPATCH_TIME_NOW,30LL*NSEC_PER_SEC))) {
        plrUiProgress(STDERR_FILENO);
        if (plrUiReopen(opened)) break;
    }
    dispatch_sync(plrUiQueue,^{plrUiHeartbeat();});
    return 1;
}
