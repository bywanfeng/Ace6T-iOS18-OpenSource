// SPDX-License-Identifier: BSD-2-Clause-Patent
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <cassert>
#include <cstdlib>
#include <vector>

// Host test exercises the decoder and Objective-C accessors. The real
// NBFunction base, handle ownership and wrapper are built in the iOS target.
@compatibility_alias NBFunction NSObject;
#include "PlrPortraitReflection.h"
using namespace plrPortrait;

static NSString *typeName(MTLDataType t) {
    switch(t) {
        case MTLDataTypeFloat: return @"float";
        case MTLDataTypeFloat2: return @"float2";
        case MTLDataTypeFloat3: return @"float3";
        case MTLDataTypeFloat4: return @"float4";
        case MTLDataTypeTexture: return @"texture2d<float, sample>";
        case MTLDataTypeSampler: return @"sampler";
        case MTLDataTypePointer: return @"float4x4"; // matrix pointee validated in RFLT
        default: abort();
    }
}

int main(int argc, char **argv) {
    @autoreleasepool {
        assert(argc==2);
        NSData *input=[[NSFileHandle fileHandleWithStandardInput] readDataToEndOfFile];
        const size_t size=input.length;
        const auto *file=(const uint8_t *)input.bytes;
        NSArray *reference=[NSJSONSerialization JSONObjectWithData:[NSData dataWithContentsOfFile:@(argv[1])] options:0 error:nil];
        assert(reference.count==135 && matches("cameracaptured",file,size));
        assert(!matches("SpringBoard",file,size) && !matches(nullptr,file,size));
        assert(!matches("cameracaptured-helper",file,size) && !matches("cameracaptured",file,size-1));
        unsigned total=0,flat=0,samplers=0,destinations=0,ok=0;
        for (NSArray *air in reference) @autoreleasepool {
            NSString *name=air[0];
            PlrPortraitFunction *f=reflect(file,size,name);
            if (!f) {fprintf(stderr,"failed %s\n",name.UTF8String);abort();}
            assert([air[1] count]==1 && [typeName(f.returnType.dataType) isEqual:air[1][0]]);
            NSArray *expected=air[2];
            unsigned i=0;
            for (PlrPortraitArgument *arg in f.arguments) {
                ++total;
                assert(arg.type==MTLBindingTypeBuffer);
                if (arg.dataType==MTLDataTypeStruct) {
                    NSString *t=arg.dataTypeDescription.typeName;
                    if ([t isEqual:@"coreimage::Sampler"]) ++samplers;
                    else if ([t isEqual:@"coreimage::Destination"]) ++destinations;
                    else abort();
                }
                for (PlrPortraitArgument *part in arg.dataTypeDescription.members ?: @[arg]) {
                    assert(i<expected.count && [expected[i][0] intValue]==(int)i);
                    assert([typeName(part.dataType) isEqual:expected[i][1]]);
                    assert([part.name isEqual:expected[i][2]]);
                    ++i;
                }
            }
            if ([name isEqual:@"_pf_highKey"]) {
                assert(f.arguments.count==2 && f.returnType.dataType==MTLDataTypeFloat4);
                assert([f.arguments[0].name isEqual:@"im"] && f.arguments[0].dataType==MTLDataTypeFloat4);
                assert([f.arguments[1].name isEqual:@"str"] && f.arguments[1].dataType==MTLDataTypeFloat);
                assert([f respondsToSelector:@selector(returnType)] && [f respondsToSelector:@selector(arguments)]);
                printf("highKey float4 (float4 im, float str) PASS\n");
            }
            assert(i==expected.count);
            flat+=i;
            ++ok;
        }
        assert(ok==135 && total==465 && flat==507 && destinations==39 && samplers==14);
        printf("RFLT=%u args=%u AIR=%u destination=%u sampler=%u PASS\n",ok,total,flat,destinations,samplers);
        assert(!reflect(file,size,nil) && !reflect(file,size,@"") && !reflect(file,size,@"_pf_absent"));
        assert(!reflect(file,size,@"_pf_highKey\0tail"));
        assert(!reflect(nullptr,size,@"_pf_highKey") && !reflect(file,size-1,@"_pf_highKey"));
        std::vector<uint8_t> copy(file,file+size);
        auto *m=copy.data();
        const auto view=findReflection({file,size},"_pf_highKey");
        assert(view.p && view.n);
        const size_t start=view.p-file;
        for (size_t at : {size_t(0),size_t(16),size_t(24),size_t(32),size_t(88),size_t(92),start-8,start,start+4}) {
            memset(m+at,0xff,4);
            assert(!matches("cameracaptured",m,size));
            assert(!reflect(m,size,@"_pf_highKey"));
            memcpy(m+at,file+at,4);
        }
        // Fuzz internal helpers independently of the outer digest check.
        unsigned steps=0;
        uint32_t rand=0x113d;
        for (size_t i=0;i<24000;++i) @autoreleasepool {
            rand=rand*1664525U+1013904223U;
            const size_t at=i%2 ? start-20+rand%(view.n+12) : rand%21000;
            const unsigned count=1+((rand>>16)&7);
            memset(m+at,(rand>>8)&255,count);
            (void)reflect(m,size,@"_pf_highKey");
            memcpy(m+at,file+at,count);
            ++steps;
        }
        assert(matches("cameracaptured",m,size));
        printf("scope, digest, missing/invalid names, bad offsets, mutations=%u PASS\n",steps);
    }
}
