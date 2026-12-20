// SPDX-License-Identifier: BSD-2-Clause-Patent
// Local PLR110/D74AP test build. Read only aggregate Data space. No directory
// scan, mount enumeration, device names, FSIDs or user file access.
#pragma once
#include <errno.h>
#include <stdarg.h>
#include <sys/mount.h>
#include "PlrUiTrace.h"

enum {
    PlrSpaceOK, PlrSpaceSyscall, PlrSpaceMount, PlrSpaceFlags,
    PlrSpaceGeometry, PlrSpaceClock,
};
struct PlrSpaceResult {
    unsigned reason, error, size;
    uint64_t blocks, free, avail;
};
static dispatch_queue_t plrSpaceQueue;
#ifndef PLR_SPACE_TEST
#define PLR_SPACE_NOW plrUiNow
#define PLR_SPACE_READ statfs
#define PLR_SPACE_AFTER(seconds, queue, block) \
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,(int64_t)(seconds)*NSEC_PER_SEC),queue,block)
#endif

// Mirror plr-mount-group.patch for unit 2. A lookup that fell through to
// the root or SystemOS overlay is a failed observation, never free space.
static struct PlrSpaceResult plrSpaceRead(void) {
    struct statfs s={0};
    struct PlrSpaceResult out={0};
    if (PLR_SPACE_READ("/private/var",&s)) {
        out.error=(unsigned)errno;
        out.reason=PlrSpaceSyscall;
    } else if (strncmp(s.f_fstypename,"apfs",sizeof("apfs")) ||
               strncmp(s.f_mntonname,"/private/var",sizeof("/private/var"))) {
        out.reason=PlrSpaceMount;
    } else if ((s.f_flags & (MNT_NODEV | MNT_NOSUID | MNT_UNION | MNT_ROOTFS | MNT_RDONLY))
               != (MNT_NODEV | MNT_NOSUID)) {
        out.reason=PlrSpaceFlags;
    } else if (s.f_bsize<512 || s.f_bsize>65536 || (s.f_bsize & (s.f_bsize-1)) ||
               !s.f_blocks || s.f_blocks>(1ULL<<31)/s.f_bsize ||
               s.f_bfree>s.f_blocks || s.f_bavail>s.f_bfree) {
        out.reason=PlrSpaceGeometry;
    } else {
        out.size=s.f_bsize;
        out.blocks=s.f_blocks;
        out.free=s.f_bfree;
        out.avail=s.f_bavail;
    }
    return out;
}

static void plrSpacePrint(const char *fmt,...) __attribute__((format(printf,1,2)));
static void plrSpacePrint(const char *fmt,...) {
    char line[256];
    va_list args;
    va_start(args,fmt);
    int n=vsnprintf(line,sizeof(line),fmt,args);
    va_end(args);
    if (n<=0 || (size_t)n>=sizeof(line) || PLR_UI_PRINT("%s",line)!=n)
        ++plrUiWriteErrors; // called only on the serial emitter
}

// One delayed job. Re-arm only after its completion record has drained.
// An arbitrarily slow statfs never holds the stream/heartbeat queue and
// can leave at most one begin plus one completion queued on the emitter.
static void plrSpaceArm(unsigned n,unsigned seconds) {
    PLR_SPACE_AFTER(seconds,plrSpaceQueue,^{
        uint64_t start=PLR_SPACE_NOW();
        dispatch_async(plrUiQueue,^{
            plrSpacePrint("PLR fsbegin v1 n=%u us=%llu\n",n,(unsigned long long)start);
        });
        struct PlrSpaceResult r=plrSpaceRead();
        uint64_t end=PLR_SPACE_NOW();
        if (end<start) {
            r=(struct PlrSpaceResult){.reason=PlrSpaceClock};
            end=start;
        }
        dispatch_async(plrUiQueue,^{
            plrSpacePrint("PLR fsstat v1 n=%u us=%llu took_us=%llu reason=%u error=%u "
                          "size=%u blocks=%llu free=%llu avail=%llu\n",
                          n,(unsigned long long)start,(unsigned long long)(end-start),
                          r.reason,r.error,r.size,(unsigned long long)r.blocks,
                          (unsigned long long)r.free,(unsigned long long)r.avail);
            plrSpaceArm(n+1,60);
        });
    });
}
static void plrSpaceStart(void) {
    plrSpaceQueue=dispatch_queue_create("org.unixnu.data.space",
        dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL,QOS_CLASS_UTILITY,0));
    dispatch_async(plrUiQueue,^{
        plrSpacePrint("PLR fswatch v1 us=%llu active=%u\n",
                      (unsigned long long)PLR_SPACE_NOW(),!!plrSpaceQueue);
        if (plrSpaceQueue) plrSpaceArm(1,5);
    });
}
