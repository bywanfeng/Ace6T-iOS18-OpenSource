// SPDX-License-Identifier: BSD-2-Clause-Patent
// Include in PlrIconProbe.m after plr_icon_stats and plr_icon_type.
// Only fixed system types. No cache overrides, writes or app enumeration.
#include "PlrGraphicMetric.h"

@protocol PlrGraphicLookup <PlrIconLookup>
- (instancetype)initWithType:(NSString *)identifier;
- (id)imageForImageDescriptor:(id)descriptor;
@end
@protocol PlrGraphicImage
- (_Bool)placeholder;
- (CGImageRef)CGImage CF_RETURNS_NOT_RETAINED;
@end
@protocol PlrGraphicDescriptor
+ (instancetype)imageDescriptorNamed:(NSString *)name;
- (CGSize)size;
- (void)setScale:(double)scale;
- (void)setDrawBorder:(_Bool)draw;
@end

struct PlrGraphicStats {
    struct PlrImageStats image;
    unsigned placeholder, opaque, span;
};

static NSString *plr_graphic_type(unsigned kind) {
    switch (kind) {
    case 0: return @"com.apple.Preferences";
    case 1: return @"com.apple.graphic-icon.wifi";
    case 2: return @"com.apple.graphic-icon.battery";
    case 3: return @"com.apple.graphic-icon.gear";
    default: return nil;
    }
}

// A completely opaque single-color tile can have the same alpha count as
// a finished symbol. Measure only a luminance range over nearly opaque pixels.
// The small temporary context is released immediately. No pixels are logged.
static unsigned plr_graphic_contrast(CGImageRef image, struct PlrGraphicStats *stats) {
    CGColorSpaceRef rgb = CGColorSpaceCreateDeviceRGB();
    if (!rgb) return PLR_ICON_ALLOC;
    CGContextRef ctx = CGBitmapContextCreate(NULL, 16, 16, 8, 0, rgb,
        (CGBitmapInfo)kCGImageAlphaPremultipliedLast | (CGBitmapInfo)kCGBitmapByteOrder32Big);
    CGColorSpaceRelease(rgb);
    if (!ctx) return PLR_ICON_ALLOC;
    unsigned rc = PLR_ICON_DRAW;
    const CGRect rect = CGRectMake(0, 0, 16, 16);
    CGContextClearRect(ctx, rect);
    CGContextSetBlendMode(ctx, kCGBlendModeCopy);
    CGContextDrawImage(ctx, rect, image);
    CGContextFlush(ctx);
    const size_t stride = CGBitmapContextGetBytesPerRow(ctx);
    const unsigned char *pixels = CGBitmapContextGetData(ctx);
    if (pixels && stride >= 64 && stride <= 4096) {
        unsigned low = 255, high = 0;
        for (unsigned y=0; y<16; ++y) for (unsigned x=0; x<16; ++x) {
            const unsigned char *p = pixels+y*stride+x*4;
            if (p[3] < 240) continue;
            unsigned luma = (54u*p[0] + 183u*p[1] + 19u*p[2] + 128u) >> 8;
            luma = (luma*255 + p[3]/2) / p[3];
            if (luma > 255) luma = 255;
            if (luma < low) low = luma;
            if (luma > high) high = luma;
            ++stats->opaque;
        }
        stats->span = stats->opaque ? high-low : 0;
        rc = PLR_ICON_OK;
    }
    CGContextRelease(ctx);
    return rc;
}

static struct PlrGraphicStats plr_graphic_query(Class iconClass, Class descClass, unsigned kind, unsigned scale) {
    struct PlrGraphicStats row = {.image.rc=PLR_ICON_CLASS, .placeholder=2};
    NSString *identifier = plr_graphic_type(kind);
    if (!iconClass || !descClass || !identifier || (scale != 2 && scale != 3)) return row;
    row.image.rc = PLR_ICON_ABI;
    id<PlrGraphicLookup> factory = [iconClass alloc];
    Class<PlrGraphicDescriptor> provider = (Class<PlrGraphicDescriptor>)descClass;
    SEL init = kind ? @selector(initWithType:) : @selector(initWithBundleIdentifier:);
    if (!plr_icon_type(factory, init, "@24@0:8@16") ||
        !plr_icon_type(provider, @selector(imageDescriptorNamed:), "@24@0:8@16")) return row;
    __attribute__((objc_precise_lifetime)) id<PlrGraphicLookup> icon = kind ?
        [factory initWithType:identifier] : [factory initWithBundleIdentifier:identifier];
    // Preferences 22G100 uses kISImageDescriptorTableUIName. The named
    // factory constructs a new 29 pt descriptor for each request.
    id<PlrGraphicDescriptor> desc =
        [provider imageDescriptorNamed:@"com.apple.IconServices.ImageDescriptor.TableUIName"];
    if (!icon || !desc) { row.image.rc = PLR_ICON_NIL; return row; }
    if (!plr_icon_type(icon, @selector(imageForImageDescriptor:), "@24@0:8@16") ||
        !plr_icon_type(desc, @selector(setScale:), "v24@0:8d16") ||
        !plr_icon_type(desc, @selector(setDrawBorder:), "v20@0:8B16") ||
        !plr_icon_type(desc, @selector(size), "{CGSize=dd}16@0:8")) return row;
    CGSize size = [desc size];
    if (size.width != 29.0 || size.height != 29.0) { row.image.rc = PLR_ICON_SIZE; return row; }
    [desc setScale:(double)scale];
    [desc setDrawBorder:1];
    // Avoid CGImageForImageDescriptor: here. In 22G100 it may substitute
    // an unlabelled CGImage when the underlying image was missing.
    __attribute__((objc_precise_lifetime)) id<PlrGraphicImage> result = [icon imageForImageDescriptor:desc];
    if (!result) { row.image.rc = PLR_ICON_NIL; return row; }
    if (plr_icon_type(result, @selector(placeholder), "B16@0:8")) row.placeholder = [result placeholder];
    if (!plr_icon_type(result, @selector(CGImage), "^{CGImage=}16@0:8")) return row;
    CGImageRef image = [result CGImage];
    row.image = plr_icon_stats(image);
    if (!row.image.rc) {
        row.image.rc = plr_graphic_contrast(image, &row);
        if (row.image.rc) row.image.alpha = 0;
    }
    return row;
}

static void plr_graphic_emit(unsigned sample, unsigned kind, unsigned scale, struct PlrGraphicStats row) {
    char record[128];
    int n = snprintf(record, sizeof record, PLR_GRAPHIC_METRIC, sample, kind, scale,
                     row.placeholder, row.image.w, row.image.h, row.image.alpha, row.opaque, row.span, row.image.rc);
    if (n <= 0 || (size_t)n >= sizeof record || !plr_graphic_metric(record)) return;
    int fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd >= 0) {
        record[n] = '\n';
        ssize_t sent = write(fd, record, (size_t)n+1);
        close(fd);
        if (sent == n+1) return;
        record[n] = 0;
    }
    os_log(OS_LOG_DEFAULT, "%{public}s", record);
}

static void plr_graphic_sample(unsigned sample, Class icon, Class desc) {
    for (unsigned kind=0; kind<4; ++kind) for (unsigned scale=2; scale<=3; ++scale) {
        @autoreleasepool {
            struct PlrGraphicStats row;
            @try { row = plr_graphic_query(icon, desc, kind, scale); }
            @catch (NSException *e) {
                (void)e;
                row = (struct PlrGraphicStats){.image.rc=PLR_ICON_EXCEPTION, .placeholder=2};
            }
            plr_graphic_emit(sample, kind, scale, row);
        }
    }
}
