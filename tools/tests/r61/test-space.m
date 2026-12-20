// SPDX-License-Identifier: BSD-2-Clause-Patent
// Link and run the generated test-only stream. The delays, the statfs result,
// LoggingSupport, and the statfs clock are synthetic. Real GCD queues.
#include <assert.h>
#include <errno.h>
#include <sys/mount.h>
#include <dispatch/dispatch.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdbool.h>

static uint64_t now;
static unsigned calls, scheduled, writes;
static dispatch_semaphore_t queued, stalled, releaseRead;
static void (^delayed)(void);
static dispatch_queue_t target;
static void arm(unsigned seconds,dispatch_queue_t queue,void (^block)(void)) {
    assert((!scheduled && seconds==5) || (scheduled && seconds==60));
    assert(!delayed);
    target=queue;
    delayed=block;
    ++scheduled;
    dispatch_semaphore_signal(queued);
}
static int writer(const char *fmt,...) {
    char line[1024];
    va_list args;
    va_start(args,fmt);
    int n=vsnprintf(line,sizeof(line),fmt,args);
    va_end(args);
    assert(n>0 && (size_t)n<sizeof(line));
    if (!strncmp(line,"PLR fs",6)) {
        assert(n<=255);
        ++writes;
    }
    return printf("%s",line);
}
static int fakeRead(const char *,struct statfs *);
#define PLR_SPACE_TEST 1
#define PLR_SPACE_NOW() (now?now:plrUiNow())
#define PLR_SPACE_READ fakeRead
#define PLR_SPACE_AFTER arm
#define PLR_UI_PRINT writer
#define main generatedMain
#include "generated.m"
#undef main

static void waitFor(dispatch_semaphore_t s) {
    assert(!dispatch_semaphore_wait(s,dispatch_time(DISPATCH_TIME_NOW,2LL*NSEC_PER_SEC)));
}
static int fakeRead(const char *path,struct statfs *s) {
    dispatch_assert_queue(plrSpaceQueue);
    dispatch_assert_queue_not(plrUiQueue);
    assert(!strcmp(path,"/private/var"));
    strcpy(s->f_mntonname,path);
    strcpy(s->f_fstypename,"apfs");
    s->f_flags=MNT_NODEV|MNT_NOSUID;
    s->f_bsize=4096;
    s->f_blocks=524288;
    s->f_bfree=200000;
    s->f_bavail=180000;
    ++calls;
    now+=39;
    switch (calls) {
        case 1:
            dispatch_semaphore_signal(stalled);
            waitFor(releaseRead);
            now+=120000000;
            break;
        case 2: s->f_bavail=50000; break;
        case 3: s->f_bfree=10000; s->f_bavail=0; break;
        case 4: errno=EIO; return -1;
        case 5: strcpy(s->f_mntonname,"/"); break;
        case 6: strcpy(s->f_mntonname,"/private/var/tmp"); break;
        case 7: strcpy(s->f_fstypename,"apfsX"); break;
        case 8: s->f_flags|=MNT_UNION; break;
        case 9: s->f_flags|=MNT_ROOTFS; break;
        case 10: s->f_flags|=MNT_RDONLY; break;
        case 11: s->f_flags&=~MNT_NODEV; break;
        case 12: s->f_flags&=~MNT_NOSUID; break;
        case 13: s->f_bsize=0; break;
        case 14: s->f_bsize=4097; break;
        case 15: s->f_blocks=UINT64_MAX; break;
        case 16: s->f_bfree=s->f_blocks+1; break;
        case 17: s->f_bavail=s->f_bfree+1; break;
        case 18: s->f_blocks=0; break;
        case 19: now-=40; break;
        case 20: s->f_bsize=512; break;
        default: break;
    }
    return 0;
}
static fx_stream_block sink;
static PlrStreamEvent done;
static char token;
static void *openTest(pid_t pid,uint32_t flags,fx_stream_block handler) {
    assert(pid==-1 && flags==0x120);
    sink=handler;
    return &token;
}
static void setTest(void *stream,PlrStreamEvent handler) {
    assert(stream==&token);
    done=handler;
}
static char *formatTest(void *event) {
    assert(event);
    return strdup("synthetic error 92 PLR fsstat v1 n=1 quoted");
}
static void runTest(void *stream) {
    assert(stream==&token && done && sink);
    waitFor(queued);
    assert(plrSpaceQueue && plrSpaceQueue!=plrUiQueue);
    now=plrUiNow()+5000000;
    for (unsigned i=1;i<=24;i++) {
        assert(scheduled==i && delayed && target==plrSpaceQueue);
        void (^fire)(void)=delayed;
        delayed=nil;
        dispatch_async(target,fire);
        if (i==1) {
            waitFor(stalled);
            // A blocked provider cannot hold up an OS message or heartbeat.
            unsigned char storage[256] __attribute__((aligned(8)))={0};
            fx_stream_entry *entry=(fx_stream_entry *)storage;
            entry->type=0x400;
            entry->pid=7;
            entry->word32=(uintptr_t)"/synthetic/SpringBoard";
            assert(sink(entry,0));
            dispatch_sync(plrUiQueue,^{ plrUiHeartbeat(); });
            assert(writes==2 && plrUiChannels[1].sent==1 && calls==1 && scheduled==1);
            assert(!delayed && dispatch_semaphore_wait(queued,DISPATCH_TIME_NOW));
            dispatch_semaphore_signal(releaseRead);
        }
        waitFor(queued);
        assert(calls==i && scheduled==i+1 && !plrUiWriteErrors);
        now+=60000000;
    }
    assert(writes==49);
    done(stream,2);
}
int main(void) {
    @autoreleasepool {
        queued=dispatch_semaphore_create(0);
        stalled=dispatch_semaphore_create(0);
        releaseRead=dispatch_semaphore_create(0);
        assert(plrLocalStream(openTest,runTest,formatTest,NULL,setTest,Nil)==1);
        assert(calls==24 && scheduled==25 && !plrUiWriteErrors);
    }
}
