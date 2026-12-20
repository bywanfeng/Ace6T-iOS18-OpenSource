// SPDX-License-Identifier: BSD-2-Clause-Patent
// Bounded observation of two stock apps and three Settings row types in
// a separate mobile launchd job.
// Do not enumerate installed apps, change icon state, or read cache contents.
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ImageIO/ImageIO.h>
#import <dispatch/dispatch.h>
#import <objc/runtime.h>
#import <os/log.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "PlrIconMetric.h"

@protocol PlrIconLookup
- (instancetype)initWithBundleIdentifier:(NSString *)bundle;
- (CGImageRef)CGImageForImageDescriptor:(id)descriptor CF_RETURNS_NOT_RETAINED;
@end
@protocol PlrIconDescriptor
- (instancetype)initWithSize:(CGSize)size scale:(double)scale;
@end
@protocol PlrIconCache
+ (id)defaultIconCache;
- (NSURL *)cacheURL;
@end

struct PlrImageStats { unsigned w, h, alpha, rc; };
enum { PLR_ICON_OK, PLR_ICON_CLASS, PLR_ICON_ABI, PLR_ICON_NIL, PLR_ICON_SIZE,
       PLR_ICON_ALLOC, PLR_ICON_DRAW, PLR_ICON_EXCEPTION };

static struct PlrImageStats plr_icon_stats(CGImageRef image) {
    if (!image) return (struct PlrImageStats){.rc=PLR_ICON_NIL};
    size_t w = CGImageGetWidth(image), h = CGImageGetHeight(image);
    if (!w || !h || w > 512 || h > 512) return (struct PlrImageStats){.rc=PLR_ICON_SIZE};
    struct PlrImageStats stats = {(unsigned)w, (unsigned)h, 0, PLR_ICON_ALLOC};
    // A single alpha plane, at native size. Never allocate an RGB copy or log pixels.
    CGContextRef ctx = CGBitmapContextCreate(NULL, w, h, 8, 0, NULL, kCGImageAlphaOnly);
    if (!ctx) return stats;
    stats.rc = PLR_ICON_DRAW;
    CGRect rect = CGRectMake(0, 0, w, h);
    CGContextClearRect(ctx, rect);
    CGContextSetBlendMode(ctx, kCGBlendModeCopy);
    CGContextDrawImage(ctx, rect, image);
    CGContextFlush(ctx);
    size_t stride = CGBitmapContextGetBytesPerRow(ctx);
    const unsigned char *bytes = CGBitmapContextGetData(ctx);
    if (bytes && stride >= w && stride <= 4096) {
        for (size_t y=0; y<h; y++) for (size_t x=0; x<w; x++)
            stats.alpha += (bytes[y*stride+x] != 0);
        stats.rc = PLR_ICON_OK;
    }
    CGContextRelease(ctx);
    return stats;
}

static int plr_icon_type(id object, SEL selector, const char *signature) {
    if (!object) return 0;
    Method m = class_getInstanceMethod(object_getClass(object), selector);
    const char *type = m ? method_getTypeEncoding(m) : NULL;
    return type && !strcmp(type, signature);
}

static unsigned plr_icon_cache(void) {
    Class<PlrIconCache> c = (Class<PlrIconCache>)NSClassFromString(@"ISIconCache");
    if (!plr_icon_type(c, @selector(defaultIconCache), "@16@0:8")) return 0;
    id<PlrIconCache> cache = [c defaultIconCache];
    if (!plr_icon_type(cache, @selector(cacheURL), "@16@0:8")) return 0;
    NSURL *url = [cache cacheURL];
    if (![url isKindOfClass:NSURL.class] || !url.isFileURL || !url.fileSystemRepresentation) return 1;
    struct stat st;
    if (lstat(url.fileSystemRepresentation, &st)) return 2;
    return S_ISDIR(st.st_mode) ? 4 : 3;
}

static struct PlrImageStats plr_icon_source(void) {
    NSURL *url = [NSURL fileURLWithPath:@"/Applications/Preferences.app/AppIcon60x60@2x.png"];
    CGImageSourceRef src = CGImageSourceCreateWithURL((__bridge CFURLRef)url, NULL);
    if (!src) return (struct PlrImageStats){.rc=PLR_ICON_NIL};
    CGImageRef image = CGImageSourceCreateImageAtIndex(src, 0, NULL);
    struct PlrImageStats result = plr_icon_stats(image);
    if (image) CGImageRelease(image);
    CFRelease(src);
    return result;
}

static struct PlrImageStats plr_icon_variant(Class iconClass, Class descClass, NSString *bundle,
                                              unsigned points, unsigned scale) {
    if (!iconClass || !descClass) return (struct PlrImageStats){.rc=PLR_ICON_CLASS};
    // ISIcon is a class cluster. Check the allocated factory, then the actual
    // result. The encodings are from D74AP 22G100, including 64-bit CGFloat.
    id<PlrIconLookup> factory = [iconClass alloc];
    id<PlrIconDescriptor> request = [descClass alloc];
    if (!plr_icon_type(factory, @selector(initWithBundleIdentifier:), "@24@0:8@16") ||
        !plr_icon_type(request, @selector(initWithSize:scale:), "@40@0:8{CGSize=dd}16d32"))
        return (struct PlrImageStats){.rc=PLR_ICON_ABI};
    __attribute__((objc_precise_lifetime)) id<PlrIconLookup> icon =
        [factory initWithBundleIdentifier:bundle];
    id desc = [request initWithSize:CGSizeMake(points, points) scale:scale];
    if (!icon || !desc) return (struct PlrImageStats){.rc=PLR_ICON_NIL};
    if (!plr_icon_type(icon, @selector(CGImageForImageDescriptor:), "^{CGImage=}24@0:8@16"))
        return (struct PlrImageStats){.rc=PLR_ICON_ABI};
    return plr_icon_stats([icon CGImageForImageDescriptor:desc]);
}

static void plr_icon_emit(unsigned sample, unsigned kind, unsigned cache, struct PlrImageStats s) {
    char record[128];
    int n = snprintf(record, sizeof record, PLR_ICON_METRIC, sample, kind, cache, s.w, s.h, s.alpha, s.rc);
    if (n <= 0 || (size_t)n >= sizeof record || !plr_icon_metric(record)) return;
    int fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd >= 0) {
        record[n] = '\n';
        ssize_t sent = write(fd, record, (size_t)n+1);
        close(fd);
        if (sent >= 0) return;
        record[n] = 0;
    }
    os_log(OS_LOG_DEFAULT, "%{public}s", record);
}

#include "PlrGraphicProbe.inc"

static void plr_icon_sample(unsigned sample) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        (void)dlopen("/System/Library/PrivateFrameworks/IconServices.framework/IconServices", RTLD_LOCAL|RTLD_LAZY);
    });
    @autoreleasepool {
        unsigned cache = 0;
        @try { cache = plr_icon_cache(); }
        @catch (NSException *e) { (void)e; }
        Class icon = NSClassFromString(@"ISIcon"), desc = NSClassFromString(@"ISImageDescriptor");
        static const unsigned sizes[][2] = {{60,2},{60,3},{28,2},{28,3},{60,2}};
        for (unsigned kind=0; kind<=sizeof sizes/sizeof sizes[0]; ++kind) {
            @autoreleasepool {
                struct PlrImageStats s;
                @try {
                    s = !kind ? plr_icon_source() :
                        plr_icon_variant(icon, desc, kind==5 ? @"com.apple.camera" : @"com.apple.Preferences",
                                         sizes[kind-1][0], sizes[kind-1][1]);
                } @catch (NSException *e) {
                    (void)e;
                    s = (struct PlrImageStats){.rc=PLR_ICON_EXCEPTION};
                }
                plr_icon_emit(sample,kind,cache,s);
            }
        }
        plr_graphic_sample(sample, icon, desc);
    }
}

extern void plr_lcs_schedule(void);
int plr_ui_probe(void);
int plr_ui_probe(void) {
    if (getuid() != 501 || geteuid() != 501) return 1;
    // This launchd job runs once with no KeepAlive. It never executes the
    // power-button, screen or touch synchronization path in the main job.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 240LL*NSEC_PER_SEC),
                   dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{ _exit(0); });
    plr_lcs_schedule();
    dispatch_queue_t q = dispatch_queue_create("org.unixnu.icons.observer",
        dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_UTILITY, 0));
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 160LL*NSEC_PER_SEC), q, ^{ plr_icon_sample(0); });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 210LL*NSEC_PER_SEC), q, ^{ plr_icon_sample(1); });
    dispatch_main();
}
