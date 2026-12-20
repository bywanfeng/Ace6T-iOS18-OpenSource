// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host only. No service, discovery, private framework, console or dispatch.
#include "PlrIconProbe.m"
#include <assert.h>
void plr_lcs_schedule(void) { abort(); }
static unsigned expectedKind, expectedScale;
static CGImageRef current;
static unsigned mode;
@interface GraphicDescriptor : NSObject<PlrGraphicDescriptor>
@property(nonatomic) double scale;
@property(nonatomic) _Bool drawBorder;
@end
@implementation GraphicDescriptor
+ (instancetype)imageDescriptorNamed:(NSString *)name {
    assert([name isEqualToString:@"com.apple.IconServices.ImageDescriptor.TableUIName"]);
    return [self new];
}
- (CGSize)size { return CGSizeMake(29,29); }
@end
@interface InvalidDescriptor : NSObject
@end
@implementation InvalidDescriptor
+ (instancetype)imageDescriptorNamed:(NSString *)name { (void)name; return [self new]; }
- (void)setScale:(double)n { (void)n; abort(); }
- (void)setDrawBorder:(int)n { (void)n; abort(); }
- (CGSize)size { abort(); }
@end
@interface TinyDescriptor : GraphicDescriptor
@end
@implementation TinyDescriptor
- (CGSize)size { return CGSizeMake(28,29); }
@end
@interface PlainGraphic : NSObject
@end
@implementation PlainGraphic
- (CGImageRef)CGImage { return current; }
@end
@interface Graphic : PlainGraphic
@end
@implementation Graphic
- (_Bool)placeholder { return mode==1; }
@end
@interface GraphicFactory : NSObject
@end
@implementation GraphicFactory
- (instancetype)initWithType:(NSString *)identifier {
    assert(expectedKind>0 && expectedKind<4);
    NSArray *names=@[@"com.apple.graphic-icon.wifi",@"com.apple.graphic-icon.battery",@"com.apple.graphic-icon.gear"];
    assert([identifier isEqualToString:names[expectedKind-1]]);
    return [super init];
}
- (instancetype)initWithBundleIdentifier:(NSString *)identifier {
    assert(!expectedKind && [identifier isEqualToString:@"com.apple.Preferences"]);
    return [super init];
}
- (id)imageForImageDescriptor:(id)desc {
    assert([desc isKindOfClass:[GraphicDescriptor class]]);
    assert([(GraphicDescriptor *)desc scale]==expectedScale && [(GraphicDescriptor *)desc drawBorder]);
    if (mode==3) return nil;
    if (mode==2) return [PlainGraphic new];
    if (mode==4) return [NSObject new];
    return [Graphic new];
}
- (CGImageRef)CGImageForImageDescriptor:(id)desc { (void)desc; abort(); }
@end
@interface InvalidFactory : NSObject
@end
@implementation InvalidFactory
- (id)initWithType:(int)n { (void)n; abort(); }
@end
static CGImageRef makeImage(unsigned width, unsigned fill) {
    CGColorSpaceRef rgb=CGColorSpaceCreateDeviceRGB();
    CGContextRef c=CGBitmapContextCreate(NULL,width,width,8,0,rgb,kCGImageAlphaPremultipliedLast);
    assert(c);
    CGRect r=CGRectMake(0,0,width,width);
    CGContextClearRect(c,r);
    if (fill) {
        CGContextSetRGBFillColor(c,0.05,0.25,0.05,1.0);
        CGContextFillRect(c,r);
    }
    if (fill==2) {
        CGContextSetRGBFillColor(c,1.0,1.0,1.0,1.0);
        CGContextFillRect(c,CGRectMake(width/4,width/4,width/2,width/2));
    }
    CGImageRef image=CGBitmapContextCreateImage(c);
    CGContextRelease(c);
    CGColorSpaceRelease(rgb);
    assert(image);
    return image;
}
int main(void) {
  @autoreleasepool {
    Class cls=[GraphicFactory class], desc=[GraphicDescriptor class];
    assert(plr_graphic_query(Nil,desc,1,2).image.rc==PLR_ICON_CLASS);
    assert(plr_graphic_query(cls,Nil,1,2).image.rc==PLR_ICON_CLASS);
    assert(plr_graphic_query(cls,desc,4,2).image.rc==PLR_ICON_CLASS);
    assert(plr_graphic_query(cls,desc,1,4).image.rc==PLR_ICON_CLASS);
    assert(plr_graphic_query([InvalidFactory class],desc,1,2).image.rc==PLR_ICON_ABI);
    assert(plr_graphic_query(cls,[InvalidDescriptor class],0,2).image.rc==PLR_ICON_ABI);
    assert(plr_graphic_query(cls,[TinyDescriptor class],0,2).image.rc==PLR_ICON_SIZE);
    unsigned n=0;
    for (expectedKind=0; expectedKind<4; ++expectedKind) {
        for (expectedScale=2; expectedScale<4; ++expectedScale) {
            unsigned width=29*expectedScale;
            for (unsigned fill=0; fill<3; ++fill) {
                current=makeImage(width,fill);
                for (mode=0; mode<5; ++mode) {
                    struct PlrGraphicStats s=plr_graphic_query(cls,desc,expectedKind,expectedScale);
                    if (mode==3 || mode==4) {
                        assert(s.placeholder==2 && s.image.rc==(mode==3 ? PLR_ICON_NIL : PLR_ICON_ABI));
                    } else {
                        assert(!s.image.rc && s.placeholder==mode && s.image.w==width && s.image.h==width);
                        assert(s.image.alpha==(fill ? width*width:0));
                        assert(s.opaque==(fill ? 256u:0));
                        assert(fill==2 ? s.span>100 : s.span<3);
                    }
                    char text[128];
                    int bytes=snprintf(text,sizeof text,PLR_GRAPHIC_METRIC,1u,expectedKind,expectedScale,
                                      s.placeholder,s.image.w,s.image.h,s.image.alpha,s.opaque,s.span,s.image.rc);
                    assert(bytes>0 && (size_t)bytes<sizeof text && plr_graphic_metric(text));
                    ++n;
                }
                CGImageRelease(current);
                current=NULL;
            }
        }
    }
    assert(n==120);
    assert(plr_graphic_metric("PLR graphic v1 sample=1 kind=3 scale=3 placeholder=2 w=512 h=512 alpha=262144 opaque=256 span=255 rc=0"));
    assert(!plr_graphic_metric("PLR graphic v1 sample=1 kind=3 scale=3 placeholder=2 w=512 h=512 alpha=262145 opaque=256 span=255 rc=0"));
    assert(!plr_graphic_metric("PLR graphic v1 sample=1 kind=3 scale=3 placeholder=2 w=512 h=512 alpha=262144 opaque=1 span=255 rc=0"));
    assert(!plr_graphic_metric("PLR graphic v1 sample=1 kind=3 scale=3 placeholder=2 w=512 h=512 alpha=262144 opaque=256 span=255 rc=0 extra"));
    puts("PASS 120 generated cases, three type icons vs app control, ABI, placeholder, nil, alpha and contrast");
  }
  return 0;
}
