// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
#include <stddef.h>

// A829 HWSCHED, single linear BGRA8 layer. Identical channel order on both
// sides. Mesa Turnip r2d_src_buffer/r2d_setup/r2d_run, A8XX register layout.
// Only driver-owned VAs. No userspace submissions or physical panel access.
namespace plr2d {
constexpr uint32_t cmd=0x70000000, source=0x72000000, bounce=0x76000000, result=0x78000000;
constexpr unsigned srcW=1290,srcH=2796,srcPitch=(4*srcW+127)&~127u;
constexpr unsigned maxPitch=5120,maxHeight=2800;
constexpr size_t page(size_t bytes) {return (bytes+4095u)&~size_t(4095);}
constexpr size_t maxOutput=page(maxPitch*maxHeight);
static_assert(bounce+page(srcPitch*srcH)<result);
// Mesa r2d_src_buffer_unaligned on A8XX. Restrict IMG_BUFFER to the
// D74AP pitch under test. Other unaligned rows retain the CPU bounce.
constexpr unsigned compactPitch=(srcW*4+63)&~63u;
enum class Input : unsigned { Staged, Texture, ImageBuffer };
constexpr Input selectInput(unsigned stride,size_t length,bool allowImage) {
    if(stride<srcW*4 || stride>65536)return Input::Staged;
    const size_t used=page(size_t(stride)*srcH);
    if(used>length || used>bounce-source)return Input::Staged;
    if(!(stride&127))return Input::Texture;
    return allowImage && stride==compactPitch ? Input::ImageBuffer : Input::Staged;
}
constexpr unsigned pitch(unsigned w) {return (w*4+127)&~127u;}
constexpr uint32_t odd(uint32_t n) {return 1u^(__builtin_popcount(n)&1u);}
constexpr uint32_t p4(uint32_t r,uint32_t n) {return 0x40000000u|(odd(r)<<27)|(r<<8)|(odd(n)<<7)|n;}
constexpr uint32_t p7(uint32_t op,uint32_t n) {return 0x70000000u|(odd(op)<<23)|(op<<16)|(odd(n)<<15)|n;}
struct Packet {
    uint32_t word[64];
    unsigned used;
    void put(uint32_t x) {if(used<64)word[used]=x; ++used;}
    void reg(uint32_t r,uint32_t v){put(p4(r,1));put(v);}
    void event(uint32_t e){put(p7(0x46,1));put(e);}
    bool build(unsigned w,unsigned h,unsigned stride,Input input=Input::Texture) {
        used=0;
        if(!((w==1272 && h==2800)||(w==1080 && h==2378)) ||
           (input==Input::Staged ? stride!=srcPitch :
            selectInput(stride,bounce-source,true)!=input))return false;
        // Same BR/sysmem layout and completion order as the board self-draw.
        put(p7(0x17,1));put((1u<<27)|1u);
        event(0x21);event(0x19);put(p7(0x26,0));
        reg(0x88e5,0xc0480108u);
        reg(0x8c01,0);reg(0x8c00,0x00f03000u);reg(0x8500,0x00f03000u);
        // TPL1_A2D_BLT_CNTL.TYPE, reset on every IB, including fallback.
        reg(0xb2d2,(input==Input::ImageBuffer ? 5u : 1u)<<29);reg(0xa9bf,0xf180);
        put(p4(0xb2c0,5));put(0x00500030);put(srcW|(srcH<<15));
        put(input==Input::Staged ? bounce : source);put(0);put(stride<<3);
        put(p4(0x8c17,4));put(0x30);put(result);put(0);put(pitch(w)>>6);
        put(p4(0x8501,6));put(0);put((srcW-1)<<8);put(0);put((srcH-1)<<8);
        put(0);put((w-1)|((h-1)<<16));
        put(p7(0x26,0));put(p7(0x2c,1));put(3);
        put(p7(0x26,0));event(0x21);put(p7(0x26,0));put(p7(0x12,0));
        return used<=64;
    }
};
}
