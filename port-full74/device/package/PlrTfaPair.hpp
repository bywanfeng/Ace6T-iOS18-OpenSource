// SPDX-License-Identifier: BSD-2-Clause-Patent
// Two TFA9866 on PLR110. The C.11 owner holds the entire bus and both
// reset lines until shutdown. No persistent calibration or MTP operation.
#pragma once
#include "PlrSpeakerProtection.hpp"

namespace plraudio::tfa {
struct Profile {
    struct Field { uint16_t reg,mask,value; };
    Field fields[2][50];
    // Stage a private copy. A valid OEM container alone is insufficient:
    // the C.11 TDM profile requests BYPUVP on both parts. The playback
    // policy requires both static UVP and OCP throughout, including init.
    bool load(const uint8_t *bytes,unsigned n) {
        if (!tfaProfile(bytes,n)) return false;
        static_assert(sizeof(fields)==600);
        __builtin_memcpy(fields,bytes+8,sizeof(fields));
        for (auto &side:fields) {
            unsigned uv=0,boost=0;
            for (auto &f:side) {
                if (f.reg==0) {
                    if (f.mask==0x400 && f.value==0x400) { ++uv; f.value=0; }
                    else if (f.mask==0x10 && f.value==0x10) ++boost;
                    else return false;
                } else if (f.reg==1 || f.reg==3 || f.reg==0x0f || (f.reg>=0x10 && f.reg<=0x1f) ||
                           (f.reg>=0x90 && f.reg<0xc0) || f.reg>0xdf) return false;
            }
            if (uv!=1 || boost!=1) return false;
        }
        return true;
    }
};

// The IO argument is the audio-only instance. Bus failures are terminal.
// Preflight *both* parts before the first change. Never infer the part from
// address: the 0x13a64 and 0x13a65 arms have different volatile settings.
template<typename IO>
class Pair {
    uint16_t rates[2];
    uint64_t epoch;
    unsigned live,down;
    bool ready,failed,shutdown;
    static bool identify(IO &io,unsigned addr,uint16_t &rate) {
        uint16_t rev,id,otp,variant,volt,control,manager;
        return io.read(addr,3,rev) && rev==0x9866 &&
            io.read(addr,0,control) && !(control&0xc0b) &&
            io.read(addr,0x12,manager) && (manager&15)==1 &&
            io.read(addr,6,id) && (id&0xff30)==0x3000 &&
            io.read(addr,0xf3,otp) && (otp&0x1800) &&
            io.read(addr,0xf0,variant) && !(variant&0x200) &&
            io.read(addr,0xf4,volt) && !(volt&0x8000) &&
            io.read(addr,2,rate) && (rate&15)==8;
    }
    static bool update(IO &io,unsigned addr,unsigned reg,unsigned mask,unsigned value) {
        uint16_t old,check;
        if ((value&~mask) || !io.read(addr,reg,old)) return false;
        const auto next=static_cast<uint16_t>((old&~mask)|value);
        if (!reg && (next&0xc02)) return false;
        if (next!=old && !io.write(addr,reg,next)) return false;
        return io.read(addr,reg,check) && !((check^next)&(mask|(reg?0:0xc0b)));
    }
    static bool manager(IO &io,unsigned addr) {
        for (unsigned i=0;i<50;++i) {
            uint16_t v;
            if (!io.read(addr,0x12,v)) return false;
            if (!(v&15)) return true;
            io.delay();
        }
        return false;
    }
    static bool configure(IO &io,unsigned addr,uint16_t rate,const Profile::Field (&list)[50]) {
        // C.11 oplus_audio_tfa98xx_v6, tfa986x_specific 0x1a9ac.
        // No register 0x76 here. It occurs in the OTHER branch. Only
        // the speaker profile sets its upper byte once cold init ends.
        constexpr uint16_t boot[][2]={
            {0,0xf241},{2,0x0628},{0x50,0xc000},{0x5a,0x5f4c},
            {0x5b,0x74e2},{0x5c,0x302b},{0x5f,0xa0},{0x62,0x5c4},
            {0x63,0x80d4},{0x67,0x66},{0x68,0x820},{0x74,0x60f0},
            {0x75,0xe00},{0x78,1},{0x7c,0x10f2},{0xcf,0x2cd7},
            {0xd7,0x1000},{0xdd,0x36}
        };
        if (!io.beginVolatile(addr)) return false;
        for (const auto &r:boot)
            if (!io.write(addr,r[0],r[1])) return false;
        if (!manager(io,addr) || !update(io,addr,4,0x40,0x40) ||
            !update(io,addr,2,0xfef,rate&0xfef)) return false;
        for (const auto &f:list)
            if (!update(io,addr,f.reg,f.mask,f.value)) return false;
        uint16_t ctl;
        return io.read(addr,0,ctl) && (ctl&0xc0b)==1;
    }
public:
    bool start(IO &io,uint64_t session,const uint8_t *source,unsigned length) {
        Profile prof{};
        if (epoch || !session || !prof.load(source,length)) return false;
        epoch=session;
        for (unsigned i=0;i<2;++i)
            if (!identify(io,0x34+i,rates[i])) return false;
        for (unsigned i=0;i<2;++i)
            if (!configure(io,0x34+i,rates[i],prof.fields[i])) return abort(io,session);
        if (!io.route()) return abort(io,session);
        for (unsigned a=0x34;a<=0x35;++a)
            if (!update(io,a,1,4,4) || !update(io,a,0,9,0)) return abort(io,session);
        ready=true;
        return true;
    }
    bool powerDown(IO &io,uint64_t session,unsigned addr) {
        if (!session || session!=epoch || addr<0x34 || addr>0x35) return false;
        // A chip that never reaches MANSTATE=0 must not delay the other
        // chip's mute request by the whole 50-poll confirmation timeout.
        // The consumer calls this once per side, using one paired result.
        if (!shutdown) {
            shutdown=true;
            ready=false;
            const bool left=update(io,0x34,0,0xc09,1);
            const bool right=update(io,0x35,0,0xc09,1);
            if (left && right) {
                for (unsigned i=0;i<50 && down!=3;++i) {
                    for (unsigned j=0;j<2;++j) {
                        if (down&(1u<<j)) continue;
                        uint16_t state;
                        if (!io.read(0x34+j,0x12,state)) { io.reset(); return false; }
                        if (!(state&15)) down|=1u<<j;
                    }
                    if (down!=3) io.delay();
                }
            }
            live&=~down;
            if (down!=3) io.reset();
        }
        return (down&(1u<<(addr-0x34)))!=0;
    }
    bool abort(IO &io,uint64_t session) {
        if (!session || session!=epoch) return false;
        failed=true;
        (void)powerDown(io,session,0x34);
        return false;
    }
    bool standby(IO &io,uint64_t session) {
        if (!session || session!=epoch || failed || !ready || down || live!=3) return false;
        // Both channels muted, VI clocks and the protected graph stay on.
        const bool left=update(io,0x34,0,8,0);
        const bool right=update(io,0x35,0,8,0);
        if (!left || !right) return abort(io,session);
        live=0;
        return true;
    }
    bool enable(IO &io,uint64_t session,unsigned addr) {
        if (!session || session!=epoch || failed || !ready || down) return false;
        if (!((addr==0x34 && !live) || (addr==0x35 && live==1))) return abort(io,session);
        if (!update(io,addr,0,8,8)) return abort(io,session);
        live|=1u<<(addr-0x34);
        return true;
    }
};
} // namespace plraudio::tfa
