// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "TouchRoute.hpp"
namespace plrdisplay {
constexpr plrtouch::Layout geometry{1272,2800,1290,2796,plrtouch::View::Proportional};
constexpr plrtouch::Layout reduced{1080,2378,1290,2796,plrtouch::View::Proportional};
inline const plrtouch::Layout *layoutFor(uint64_t w,uint64_t h){
    if(w==geometry.panelW && h==geometry.panelH)return &geometry;
    if(w==reduced.panelW && h==reduced.panelH)return &reduced;
    return nullptr;
}
struct Surface { uintptr_t base; size_t bytes, stride; unsigned width,height; };
inline bool valid(const Surface &s,unsigned width,unsigned height){
    return s.base && !(s.base&3) && s.width==width && s.height==height &&
        s.stride>=4*width && !(s.stride&3) && s.stride<=65536 &&
        s.bytes==height*s.stride && s.base<=UINTPTR_MAX-s.bytes;
}
// Both source and destination widths are fixed after validation. Preserve
// nearest-neighbour rounding, without a variable divide in every pixel copy.
template<unsigned Width> struct Columns {
    uint16_t index[Width]{};
    constexpr Columns() {
        for(unsigned x=0;x<Width;x++)
            index[x]=uint16_t((x*(geometry.viewW-1u)+(Width-1)/2)/(Width-1));
    }
};
static_assert(geometry.viewW==reduced.viewW && geometry.viewH==reduced.viewH);
inline bool render(Surface dst,Surface src){
    const auto *layout=layoutFor(dst.width,dst.height);
    if(!layout || !valid(dst,layout->panelW,layout->panelH) ||
       !valid(src,geometry.viewW,geometry.viewH) ||
       (dst.base<src.base+src.bytes && src.base<dst.base+dst.bytes))return false;
    static constexpr Columns<geometry.panelW> fullX{};
    static constexpr Columns<reduced.panelW> reducedX{};
    const uint16_t *column=dst.width==geometry.panelW ? fullX.index : reducedX.index;
    for(unsigned y=0;y<dst.height;y++){
        unsigned sy=(y*(src.height-1)+(dst.height-1)/2)/(dst.height-1);
        auto *out=reinterpret_cast<volatile uint32_t *>(dst.base+y*dst.stride);
        auto *in=reinterpret_cast<const uint32_t *>(src.base+sy*src.stride);
        // As in NativeLegacyRequest, pair naturally aligned panel stores.
        // Keep the exact D74AP resampling and force opaque alpha per pixel.
        unsigned x=0;
        if(!(reinterpret_cast<uintptr_t>(out)&7u)){
            typedef uint64_t __attribute__((may_alias)) PixelPair;
            auto *pairs=reinterpret_cast<volatile PixelPair *>(out);
            for(;x+1<dst.width;x+=2)
                pairs[x/2]=uint64_t(in[column[x]])|(uint64_t(in[column[x+1]])<<32)|0xff000000ff000000ULL;
        }
        for(;x<dst.width;x++)out[x]=in[column[x]]|0xff000000u;
    }
    return true;
}
}

namespace plrdisplay {
// The A2D sampler uses pixel centres. Inspect a grid before trusting the
// first completed frame, allowing a neighbour at a nearest-sample tie.
inline bool checkScaled(const Surface &d,const Surface &s){
    if(!valid(s,geometry.viewW,geometry.viewH) || !layoutFor(d.width,d.height) ||
       !valid(d,d.width,d.height))return false;
    for(unsigned j=0;j<9;++j)for(unsigned i=0;i<9;++i){
        unsigned x=(d.width-1)*i/8,y=(d.height-1)*j/8;
        uint32_t v=reinterpret_cast<const uint32_t *>(d.base+y*d.stride)[x];
        unsigned sx=(2*x+1)*s.width/(2*d.width),sy=(2*y+1)*s.height/(2*d.height);
        bool ok=false;
        for(unsigned r=sy?sy-1:0;r<s.height && r<=sy+1;r++){
            auto *row=reinterpret_cast<const uint32_t *>(s.base+r*s.stride);
            for(unsigned c=sx?sx-1:0;c<s.width && c<=sx+1;c++)
                ok|=((row[c]^v)&0xffffffu)==0;
        }
        if(!ok)return false;
    }
    return true;
}
// 64-byte bursts on the private, completed linear A829 output only.
// The destination must be a write-combined RAM framebuffer. Use integer
// registers only, without reading back the scanout or touching row padding.
inline bool copyScaled(Surface dst,Surface src,bool combine=false){
    if(combine && !((dst.base|src.base|dst.stride|src.stride)&15u) &&
       (dst.width==1272 || dst.width==1080) && dst.width==src.width && dst.height==src.height &&
       valid(dst,dst.width,dst.height) && valid(src,src.width,src.height) &&
       (dst.base>=src.base+src.bytes || src.base>=dst.base+dst.bytes)) {
        typedef uint64_t __attribute__((may_alias)) Word;
        constexpr Word alpha=0xff000000ff000000ULL;
        const unsigned words=dst.width/2u;
        for(unsigned y=0;y<dst.height;y++) {
            const auto *in=reinterpret_cast<const Word *>(src.base+y*src.stride);
            auto *out=reinterpret_cast<volatile Word *>(dst.base+y*dst.stride);
            unsigned i=0;
            for(;i+8u<=words;i+=8u){
                const Word a=in[i]|alpha,b=in[i+1]|alpha,c=in[i+2]|alpha,d=in[i+3]|alpha;
                const Word e=in[i+4]|alpha,f=in[i+5]|alpha,g=in[i+6]|alpha,h=in[i+7]|alpha;
#if defined(__aarch64__)
                __asm__ volatile(
                    "stp %x1,%x2,[%x0]\n"
                    "stp %x3,%x4,[%x0,#16]\n"
                    "stp %x5,%x6,[%x0,#32]\n"
                    "stp %x7,%x8,[%x0,#48]"
                    :: "r"(out+i),"r"(a),"r"(b),"r"(c),"r"(d),"r"(e),"r"(f),"r"(g),"r"(h)
                    : "memory");
#else
                out[i]=a;out[i+1]=b;out[i+2]=c;out[i+3]=d;
                out[i+4]=e;out[i+5]=f;out[i+6]=g;out[i+7]=h;
#endif
            }
            for(;i<words;i++)out[i]=in[i]|alpha;
        }
        return true;
    }
    typedef uint64_t __attribute__((may_alias)) Pair;
    for(unsigned y=0;y<dst.height;y++){
        uintptr_t dest=dst.base+dst.stride*y,source=src.base+src.stride*y;
        if(!((dest|source)&7u) && !(dst.width&1u)){
            auto *in=reinterpret_cast<const Pair *>(source);
            auto *out=reinterpret_cast<volatile Pair *>(dest);
            // Same four pairs per iteration as Ace6t NativeLegacyRequest.
            // Keep alpha opaque and exclude the GPU's extra 32 bytes per row.
            constexpr Pair mask=0xff000000ff000000ULL;
            unsigned i=0;
            for(;i+4<=dst.width/2;i+=4){
                const Pair a=in[i]|mask,b=in[i+1]|mask,c=in[i+2]|mask,d=in[i+3]|mask;
                out[i]=a;out[i+1]=b;out[i+2]=c;out[i+3]=d;
            }
            for(;i<dst.width/2;++i)out[i]=in[i]|mask;
        }else{
            auto *in=reinterpret_cast<const uint32_t *>(source);
            auto *out=reinterpret_cast<volatile uint32_t *>(dest);
            for(unsigned x=0;x<dst.width;x++)out[x]=in[x]|0xff000000u;
        }
    }
    return false;
}
}
#ifdef KERNEL
#include <IOKit/IOMemoryDescriptor.h>
#include "PlrPresent.hpp"
bool plr_gpu_scale(IOMemoryDescriptor *,plrdisplay::Surface,plrdisplay::Surface,plrdisplay::PresentTiming &);
IOReturn plr_present_frame(IOMemoryMap *scan,IOMemoryDescriptor *canvas,size_t stride,IOMemoryDescriptor *allocation);
IOReturn plr_blank_frame(IOMemoryMap *scan);
bool plr_console_geometry(plrtouch::Layout &out);
#endif
