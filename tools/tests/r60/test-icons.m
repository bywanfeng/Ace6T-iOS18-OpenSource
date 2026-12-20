// SPDX-License-Identifier: BSD-2-Clause-Patent
// No private framework is loaded in the host test.
#include "PlrIconProbe.m"
#include <assert.h>

static CGImageRef makeImage(unsigned w, unsigned h, unsigned filled) {
    CGColorSpaceRef rgb=CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx=CGBitmapContextCreate(NULL,w,h,8,0,rgb,kCGImageAlphaPremultipliedLast);
    assert(ctx && filled<=w);
    CGContextClearRect(ctx,CGRectMake(0,0,w,h));
    CGContextSetRGBFillColor(ctx,0.08,0.22,0.09,0.75);
    CGContextFillRect(ctx,CGRectMake(0,0,filled,h));
    CGImageRef image=CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    CGColorSpaceRelease(rgb);
    assert(image);
    return image;
}
@interface TestRequest : NSObject<PlrIconDescriptor>
@property CGSize size;
@property double scale;
@end
@implementation TestRequest
- (instancetype)initWithSize:(CGSize)size scale:(double)scale {
    if ((self=[super init])) { _size=size; _scale=scale; }
    return self;
}
@end
static CGImageRef variant;
@interface TestIcon : NSObject<PlrIconLookup>
@end
@implementation TestIcon
- (instancetype)initWithBundleIdentifier:(NSString *)bundle {
    if (![bundle isEqualToString:@"test"]) return nil;
    return [super init];
}
- (CGImageRef)CGImageForImageDescriptor:(id)desc {
    TestRequest *request=desc;
    assert(request.size.width==28 && request.scale==2);
    return variant;
}
@end
@interface TestWrongABI : NSObject
- (id)initWithSize:(int)size scale:(int)scale;
@end
@implementation TestWrongABI
- (id)initWithSize:(int)size scale:(int)scale { (void)size; (void)scale; abort(); }
@end
void plr_lcs_schedule(void) { abort(); }
int main(void) {
 @autoreleasepool {
    assert(plr_icon_stats(NULL).rc==PLR_ICON_NIL);
    for (unsigned w=28;w<=180;w+=4) {
        for (unsigned fill=0;fill<=w;fill+=w/2) {
            CGImageRef image=makeImage(w,w,fill);
            struct PlrImageStats s=plr_icon_stats(image);
            assert(s.w==w && s.h==w && s.alpha==w*fill && !s.rc);
            CGImageRelease(image);
        }
    }
    CGImageRef large=makeImage(513,16,0);
    assert(plr_icon_stats(large).rc==PLR_ICON_SIZE);
    CGImageRelease(large);
    variant=makeImage(56,56,31);
    struct PlrImageStats control=plr_icon_variant([TestIcon class],[TestRequest class],@"test",28,2);
    assert(!control.rc && control.alpha==56*31 && control.w==56);
    assert(plr_icon_variant([TestIcon class],[TestWrongABI class],@"test",28,2).rc==PLR_ICON_ABI);
    assert(plr_icon_variant([TestIcon class],[TestRequest class],@"none",28,2).rc==PLR_ICON_NIL);
    assert(plr_icon_variant(Nil,[TestRequest class],@"test",28,2).rc==PLR_ICON_CLASS);
    CGImageRelease(variant);
    assert(plr_icon_metric("PLR icons v1 sample=0 kind=1 cache=4 w=120 h=120 alpha=14400 rc=0"));
    assert(!plr_icon_metric("PLR icons v1 sample=1 kind=0 cache=4 w=1 h=1 alpha=2 rc=0"));
    assert(!plr_icon_metric("PLR icons v1 sample=1 kind=0 cache=4 w=1 h=1 alpha=0 rc=1 extra"));
    assert(plr_metal_metric("iconservicesagent","PLR metal v1 role=3 event=0"));
    assert(!plr_metal_metric("Preferences","PLR metal v1 role=3 event=0"));
    assert(!plr_metal_metric("Preferences","PLR metal v1 role=4 event=0"));
    assert(!plr_metal_metric("Preferences","PLR metal v1 role=4 event=1\nextra"));
    puts("PASS 117 native-size alpha samples, selector encodings, nil/oversize and source-specific event checks");
 }
 return 0;
}
