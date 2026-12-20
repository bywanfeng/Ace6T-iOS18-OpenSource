// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host only. Compile the driver's actual Port, Pair, Board and Playback.
// Replace the physical bus, IO windows, DMA lease and supervisor with RAM.
#if defined(KERNEL) || defined(NDEBUG)
#error host tests require assertions
#endif
#include "rig.inc"
#include "PlrTfaBoard.hpp"
#include "PlrAdspDma.hpp"
#include "PlrTfaPair.hpp"
using namespace plraudio::tfa;
namespace {
struct Machine {
    Rig *r;
    uint16_t reg[2][256];
    unsigned ops,failAt,writes,cold,last,mode,on,off;
    unsigned reset,withdrawn,opens,closes,delay;
    bool lease,thermal,watchdog;
    uint32_t gpio[4];
    void init(Rig *v) {
        *this={};
        r=v;
        lease=thermal=watchdog=true;
        for (auto &c:reg) {
            c[0]=0xf240;c[2]=8;c[3]=0x9866;c[6]=0x3000;c[0xf3]=0x800;
            c[0x10]=14;c[0x11]=0x81;c[0x12]=1;
        }
    }
} m;
}
uint64_t mach_absolute_time() {return m.r->now;}
void absolutetime_to_nanoseconds(uint64_t a,uint64_t *n){ *n=a*1000000; }
void IOSleep(unsigned delay){m.delay+=delay;}
constexpr unsigned kIOMapAnywhere=1,kIOMapInhibitCache=2;
#define OSSafeReleaseNULL(p) do { (p)=nullptr; } while (0)
void OSSynchronizeIO() {}
struct IOMemoryMap {
    unsigned slot;
    uintptr_t getVirtualAddress() { return uintptr_t(&m.gpio[slot]); }
};
struct IODeviceMemory {
    IOMemoryMap mm;
    static IODeviceMemory *withRange(uint64_t a,unsigned n) {
        static IODeviceMemory windows[4]{{{0}},{{1}},{{2}},{{3}}};
        const auto index=(a-0x0f100000)/4096-121;
        assert(n==4096 && index<4 && !(a&4095));
        return &windows[index];
    }
    IOMemoryMap *map(unsigned n) { assert(n==3);return &mm; }
};
namespace PlrTfaI2c {
struct Ace6tGpioI2c {
    bool open(uint64_t a,uint64_t b,bool pull) {
        assert(a==0xf134000 && b==0xf135000 && pull);++m.opens;return true;
    }
    void close(){++m.closes;}
    bool readRegister(unsigned a,unsigned reg,uint8_t (&bytes)[2]) {
        assert(a>=0x34 && a<=0x35 && reg<=255);
        if (m.mode==13 && reg==0x11) m.r->now+=3;
        if (++m.ops==m.failAt) return false;
        auto v=m.reg[a-0x34][reg];
        if (m.mode==15 && reg==0x12 && m.off && a==0x34) v=6;
        if (m.mode==4 && reg==0 && m.on) v|=0x400;
        bytes[0]=uint8_t(v>>8);bytes[1]=uint8_t(v);
        return true;
    }
    bool writeRegister(unsigned a,unsigned reg,uint16_t v) {
        assert(a>=0x34 && a<=0x35 && reg<=0xdf);
        if (++m.ops==m.failAt) return false;
        const unsigned idx=a-0x34;
        ++m.writes;
        if (reg==0x76 && v==0xbf00) ++m.cold;
        if (!reg) {
            assert(!(v&0xc02));
            if (v&8) {
                assert(m.r->p.viRunning && m.r->cleans>0 && publications==1);
                if (idx==1 && m.mode==1) return false;
                m.on|=1u<<idx;
            }
            if ((v&1) && m.on) {
                m.off|=1u<<idx;
                if (idx && m.mode==15) assert(!m.delay);
                if (m.mode==2 && !idx) return false;
            }
            m.reg[idx][0x12]=v&1?0:v&8?9:6;
            m.reg[idx][0x11]=v&1?0:v&8?0x681:0x81;
        }
        m.reg[idx][reg]=v;
        return true;
    }
};
}
namespace plraudio::domain {
extern "C" bool plr_adsp_dma_pcm(uint64_t gen,Pcm *v) {
    auto &b=m.r->owner;
    if (!m.lease || gen!=91) return false;
    *v={gen,b.lease.epoch,b.lease.key,b.physical,b.device,b.pcm,b.pcmBytes};
    return true;
}
extern "C" bool plr_adsp_dma_clean(uint64_t gen,const void *p,unsigned n) {
    return gen==91 && m.r->owner.clean(m.r,epoch,p,n);
}
extern "C" bool plr_adsp_dma_withdraw(uint64_t gen) {
    assert(gen==91); ++m.withdrawn; m.lease=false;return true;
}
}
#include "board.inc"
static Supervisor supervisor(Rig &r) {
    Supervisor s{};
    s.ctx=&r;s.generation=91;s.source=r.owner.sourceId;s.snapshot=r.owner.snapshotId;
    s.preEnable[0]=s.preEnable[1]=6;
    s.owns=[](void *p,uint64_t g,const PlrAudioLease &l){
        return p==m.r && g==91 && m.lease && !memcmp(&m.r->owner.lease,&l,sizeof(l));};
    s.records=[](void *p,uint64_t g,calibration::Snapshot &out) {
        if (m.mode==14 && m.gpio[3]) return false;
        return g==91 && m.r->owner.records(p,m.r->owner.lease,out);
    };
    s.limits=[](void *,uint64_t g,unsigned i,uint64_t &t,bool &th,bool &wd) {
        t=m.r->now;th=m.thermal;wd=m.watchdog;return g==91 && i<2;
    };
    s.feedback=[](void *p,uint64_t g,SpeakerFeedback &f) {
        return g==91 && m.r->owner.feedback(p,epoch,f);
    };
    s.reset=[](void *,uint64_t g) { ++m.reset; return g==91 && m.mode!=14; };
    return s;
}
static void finish(Rig &r) {
    r.play.stop();
    plr_tfa_end();
    assert(m.opens==m.closes);
    for (uint32_t x:m.gpio) assert(!x);
}
static unsigned attempt(unsigned mode,unsigned fail=0) {
    Rig r; m.init(&r);
    auto sup=supervisor(r);
    auto &l=r.owner.lease;
    assert(!plr_tfa_supervise(&sup));
    assert(plr_tfa_stage(&l,profile,sizeof(profile)));
    assert(!plr_tfa_stage(&l,profile,sizeof(profile)));
    assert(plr_tfa_join(&r.play,&l) && !m.opens && !publications);
    auto wrong=l;wrong.key++;
    assert(!plr_tfa_join(&r.play,&wrong));
    auto stale=sup;stale.generation++;
    assert(!plr_tfa_supervise(&stale));
    assert(plr_tfa_supervise(&sup) && !plr_tfa_supervise(&sup));
    m.failAt=fail;
    if (mode==5) m.reg[1][0xf4]=0x8000;
    if (mode==6) m.reg[1][6]|=0x0100;
    if (mode==7) m.reg[1][3]=0x9865;
    if (mode==8) r.snapshot.re[9]='6';
    if (mode==9) m.lease=false;
    if (mode==14) {
        m.mode=mode;
        assert(!plr_tfa_join(&r.play,&l) && !plr_tfa_join(&r.play,&l));
        assert((m.reg[0][0]&0xc0b)==1 && (m.reg[1][0]&0xc0b)==1);
        plr_tfa_end();
        assert(m.reset && !m.closes && m.withdrawn && !m.on);
        m.mode=0;
        finish(r);return 0;
    }
    if (mode>=5 && mode<=9) {
        assert(!plr_tfa_join(&r.play,&l) && !m.writes && !publications);
        finish(r);return 0;
    }
    if (fail) {
        assert(!plr_tfa_join(&r.play,&l) && m.reset && !m.on);
        finish(r);return 0;
    }
    assert(plr_tfa_join(&r.play,&l));
    assert(!m.cold && m.writes && !m.on && m.opens==1 && !publications);
    for (unsigned i=0;i<2;++i) assert(!(m.reg[i][0]&0xc0b));
    for (unsigned i=0;i<4;++i) assert(m.gpio[i]==(i==3?0x45u:0x44u));
    const auto total=m.ops;
    for (unsigned i=0;i<23;++i) assert(r.step() && r.reply(i) && !m.on);
    assert(r.step() && publications==1 && !m.on);
    r.produce(2); assert(r.step() && !m.on);
    r.produce(1); m.mode=mode;
    if (mode==1 || mode==4) {
        assert(!r.step() && m.off==3 && m.withdrawn && !control->state);
    } else {
        assert(r.step() && m.on==3 && r.cleans==3);
        if (mode==2 || mode==3 || (mode>9 && mode!=13)) {
            if (mode==15) m.thermal=false;
            if (mode==2) m.thermal=false;
            if (mode==3) m.watchdog=false;
            if (mode==10) r.stallVi=2;
            if (mode==11) r.damage=4;
            if (mode==12) m.lease=false;
            assert(!r.step() && m.withdrawn && m.off==3 && !control->state);
            if (mode==2) assert(m.reset);
            if (mode==15) assert(m.reset && m.delay==50);
        } else {
            assert(r.reply(25) && r.reply(23) && r.reply(24) && r.step());
            assert(r.play.completed==3 && control->out_frames==1440);
            unsigned firstClose=26;
            if (mode==13) {
                for (unsigned i=0;i<16;++i) assert(r.step());
                assert(!(m.reg[0][0]&9) && !(m.reg[1][0]&9) && !m.off && control->state);
                assert(request(&user,false)==kIOReturnSuccess && request(&user,true)==kIOReturnSuccess);
                m.on=0;
                r.produce(2);assert(r.step() && !m.on && r.cleans==3);
                r.produce(1);assert(r.step() && m.on==3 && r.cleans==6 && publications==1);
                assert(!r.reply(23) && r.reply(26) && r.reply(27) && r.reply(28) && r.step());
                assert(r.play.completed==6 && control->out_frames==1440);
                firstClose=29;
            }
            assert(r.play.drain(epoch) && !control->state && m.off==3 && !m.reset);
            for (unsigned i=firstClose;i<firstClose+6;++i) assert(r.step() && r.reply(i));
            assert(r.play.phase==Playback::Closed && !m.withdrawn);
        }
    }
    finish(r);
    return total;
}
int main(int argc,char **argv) {
    assert(argc==3);
    read(argv[2],profile,sizeof(profile));
    input.reset();
    route::Plan plan{};
    assert(!plan.build(4096,[&](const route::File &f,uint8_t *out) {
        read(std::string(argv[1])+"/"+f.name,out,f.bytes);return 0;
    },[](const uint8_t *p,unsigned n){return input.record(p,n);}));
    assert(input.seal(plan.packets,plan.records));
    Profile fixed{};
    assert(fixed.load(profile,sizeof(profile)));
    for (unsigned side=0;side<2;++side) {
        uint16_t old=0;
        for (unsigned i=0;i<50;++i) {
            Profile::Field x;
            memcpy(&x,profile+8+6*(50*side+i),sizeof(x));
            if (x.reg==0) old=uint16_t((old&~x.mask)|x.value);
        }
        SpeakerHealth h={epoch,100,100,0x34+side,0x9866,old,14,0x81,6,0,true,true,true};
        assert((old&0x400) && !h.good(epoch,100,side,false,6));
    }
    const auto n=attempt(0);
    for (unsigned i=1;i<=15;++i) attempt(i);
    for (unsigned i=1;i<=n;++i) attempt(0,i);
    printf("PASS C.11 UVP conflict 2/2, muted init, 21 graph commands, HAL restart 2x3 periods, 6ms stereo acquisition, paired shutdown, 14 faults, %u I2C failure positions. Host only.\n",n);
}
