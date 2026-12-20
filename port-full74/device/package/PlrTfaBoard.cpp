// SPDX-License-Identifier: BSD-2-Clause-Patent
// PLR110 / C.11. Serialized with the motion and AudioReach worker.
// Never expose a pin, address, raw register or amplifier command to HAL.
#include "Ace6tSmemBus.h"
#include <kern/clock.h>
#include "PlrTfaI2c.h"
#include "PlrAdspDma.hpp"
#include "PlrTfaPair.hpp"
#include "PlrTfaBoard.hpp"

namespace plraudio::tfa {
namespace {
using namespace domain;
static constexpr uint64_t tlmm=0x0f100000;
static uint64_t nowMs(void *) {
    uint64_t ns;
    absolutetime_to_nanoseconds(::mach_absolute_time(),&ns);
    return ns/1000000;
}
struct Port {
    PlrTfaI2c::Ace6tGpioI2c bus;
    IOMemoryMap *pin[4];
    volatile uint32_t *ctl[4];
    uint32_t saved[4];
    bool opened;
    Supervisor sup;
    PlrAudioLease lease;

    bool held() const {
        return sup.ctx && sup.owns && sup.owns(sup.ctx,sup.generation,lease);
    }
    bool read(unsigned addr,unsigned reg,uint16_t &word) {
        uint8_t bytes[2];
        if (!opened || addr<0x34 || addr>0x35 || reg>255 ||
            !bus.readRegister(static_cast<uint8_t>(addr),static_cast<uint8_t>(reg),bytes)) return false;
        word=static_cast<uint16_t>((uint16_t(bytes[0])<<8)|bytes[1]);
        return true;
    }
    bool write(unsigned addr,unsigned reg,uint16_t word) {
        if (!opened || addr<0x34 || addr>0x35 || reg>0xdf) return false;
        const bool shutdown=!reg && (word&0xc0b)==1;
        if ((!reg && (word&0xc02)) || (!shutdown && !held())) return false;
        return bus.writeRegister(static_cast<uint8_t>(addr),static_cast<uint8_t>(reg),word);
    }
    // Standard vendor volatile register sequence, as in the pinned
    // PLR110 SpeakerHardware::configure. No MTP, OTP or calibration writes.
    bool beginVolatile(unsigned addr) {
        uint16_t latch;
        return write(addr,0x0f,0x5a6b) && read(addr,0xfb,latch) &&
            write(addr,0xa0,static_cast<uint16_t>(latch^0x5a)) && write(addr,0xa1,0x5a);
    }
    void delay() { IOSleep(1); }
    bool reset() { return sup.reset && sup.reset(sup.ctx,sup.generation); }
    bool open() {
        if (opened || !held()) return false;
        opened=bus.open(tlmm+52*4096,tlmm+53*4096,true);
        if (!opened) bus.close();
        return opened;
    }
    bool route() {
        // Resolve all four pin windows before touching the first mux.
        for (unsigned i=0;i<4;++i) {
            auto *m=IODeviceMemory::withRange(tlmm+(121+i)*4096,4096);
            pin[i]=m?m->map(kIOMapAnywhere|kIOMapInhibitCache):nullptr;
            OSSafeReleaseNULL(m);
            if (!pin[i] || !pin[i]->getVirtualAddress()) return false;
        }
        for (unsigned i=0;i<4;++i) {
            if (!held()) return false;
            auto *p=reinterpret_cast<volatile uint32_t *>(pin[i]->getVirtualAddress());
            const uint32_t old=*p;
            if ((old&0x800) && !(old&0x1000)) return false;
            // fm_i2s1: SCK, SD0 (VI), WS, SD1 (playback with pull-down).
            const uint32_t mux=(old&~0x3ffu)|0x44u|unsigned(i==3);
            saved[i]=old;
            ctl[i]=p;
            *p=mux;
            OSSynchronizeIO();
            if (*p!=mux) return false;
        }
        return true;
    }
    void close() {
        for (unsigned i=4;i--;) {
            if (ctl[i]) { *ctl[i]=saved[i]; OSSynchronizeIO(); ctl[i]=nullptr; }
            OSSafeReleaseNULL(pin[i]);
        }
        if (opened) { bus.close(); opened=false; }
    }
};
struct Board {
    Port port;
    Pair<Port> amps;
    uint8_t profile[608];
    SpeakerCalibration expected;
    bool staged,attempted;
    Playback *bound;
    uint64_t generation() const { return port.sup.generation; }
    bool epoch(uint64_t e) const { return e && port.lease.epoch==e; }
    bool same(const PlrAudioLease &l) const { return !__builtin_memcmp(&l,&port.lease,sizeof(l)); }
    static Board &self(void *p) { return *static_cast<Board *>(p); }
    static bool records(void *p,const PlrAudioLease &l,calibration::Snapshot &s) {
        auto &b=self(p);
        auto &u=b.port.sup;
        return b.same(l) && b.port.held() && u.records(u.ctx,b.generation(),s);
    }
    static bool mapped(void *p,uint64_t e,uint64_t key,uint64_t pa,uint64_t device,const void *cpu,unsigned bytes) {
        auto &b=self(p);
        Pcm v{};
        return b.epoch(e) && b.port.held() && plr_adsp_dma_pcm(b.generation(),&v) &&
            v.generation==b.generation() && v.epoch==e && v.key==key && v.physical==pa &&
            v.device==device && v.cpu==cpu && v.bytes==bytes;
    }
    static bool clean(void *p,uint64_t e,const void *cpu,unsigned n) {
        auto &b=self(p);
        return b.epoch(e) && b.port.held() && plr_adsp_dma_clean(b.generation(),cpu,n);
    }
    static bool sample(void *p,uint64_t e,unsigned index,SpeakerHealth &s) {
        auto &b=self(p);
        s={};
        if (!b.epoch(e) || index>=2) return false;
        s.session=e;
        s.stamp=nowMs(nullptr);
        if (!s.readRegisters(index,[&](unsigned a,unsigned r,uint16_t &v){return b.port.read(a,r,v);}))
            return false;
        // Power-off confirmation remains possible after loss of VI.
        if ((s.control&9)==1) return true;
        auto &u=b.port.sup;
        s.viActive=b.port.held() && u.limits(u.ctx,b.generation(),index,s.viStamp,
                                             s.withinThermalLimit,s.watchdogArmed);
        return s.viActive;
    }
    static bool feedback(void *p,uint64_t e,SpeakerFeedback &f) {
        auto &b=self(p);
        auto &u=b.port.sup;
        return b.epoch(e) && b.port.held() && u.feedback(u.ctx,b.generation(),f);
    }
    static bool enable(void *p,uint64_t e,unsigned addr) {
        auto &b=self(p);
        return b.epoch(e) && b.port.held() && b.amps.enable(b.port,e,addr);
    }
    static bool off(void *p,uint64_t e,unsigned addr) {
        auto &b=self(p);
        return b.amps.powerDown(b.port,e,addr);
    }
    static bool standby(void *p,uint64_t e) {
        auto &b=self(p);
        return b.epoch(e) && b.port.held() && b.amps.standby(b.port,e);
    }
    static bool reset(void *p,uint64_t e) {
        auto &b=self(p);
        return b.epoch(e) && b.port.reset();
    }
    static void quarantine(void *p,uint64_t e) {
        auto &b=self(p);
        if (b.epoch(e)) (void)plr_adsp_dma_withdraw(b.generation());
    }
    bool bind(Playback &play) {
        auto &u=port.sup;
        auto &l=port.lease;
        Pcm v{};
        if (!port.held() || !plr_adsp_dma_pcm(generation(),&v)) return false;
        calibration::Snapshot s{};
        PlaybackBoard b{};
        b.lease=l; b.sourceId=u.source; b.snapshotId=u.snapshot;
        if (!records(this,l,s) || s.reBytes>sizeof(s.re) || s.f0Bytes>sizeof(s.f0) ||
            !calibration::decode(s.layout,{s.re,s.reBytes,u.source,u.snapshot},
                                 {s.f0,s.f0Bytes,u.source,u.snapshot},b.calibration)) return false;
        b.ctx=this; b.clockMs=nowMs;
        b.preEnable[0]=u.preEnable[0]; b.preEnable[1]=u.preEnable[1];
        b.physical=v.physical; b.device=v.device; b.pcm=v.cpu; b.pcmBytes=v.bytes;
        b.records=records; b.mapped=mapped; b.clean=clean; b.sample=sample; b.feedback=feedback;
        b.enable=enable; b.powerDown=off; b.resetPair=reset; b.quarantine=quarantine;
        b.standby=standby;
        if (!s.matches(l,expected,u.source,u.snapshot) || !b.valid(l.epoch) || !port.open()) return false;
        const bool configured=amps.start(port,l.epoch,profile,sizeof(profile));
        if (!configured || !play.bind(l.epoch,b,PlaybackHal::kernel())) {
            if (configured) amps.abort(port,l.epoch);
            if (port.reset()) port.close();
            quarantine(this,l.epoch);
            return false;
        }
        bound=&play;
        return true;
    }
};
static Board board{};
} // namespace

extern "C" bool plr_tfa_stage(const PlrAudioLease *l,const uint8_t *profile,unsigned n) {
    Profile plan{};
    if (board.staged || !l || !domain::valid(*l) || !plan.load(profile,n)) return false;
    board.port.lease=*l;
    __builtin_memcpy(board.profile,profile,n);
    board.staged=true;
    return true;
}
extern "C" bool plr_tfa_supervise(const Supervisor *s) {
    if (!board.staged || board.attempted || board.generation() || !s || !s->ctx ||
        !s->generation || !s->source || !s->snapshot || !s->owns || !s->records ||
        !s->limits || !s->feedback || !s->reset || !s->owns(s->ctx,s->generation,board.port.lease))
        return false;
    // Pin the first paired observation now. A second, internally valid
    // record under the same snapshot id cannot replace it before bind.
    calibration::Snapshot sample{};
    SpeakerCalibration expected{};
    if (!s->records(s->ctx,s->generation,sample) || sample.reBytes>sizeof(sample.re) ||
        sample.f0Bytes>sizeof(sample.f0) ||
        !calibration::decode(sample.layout,{sample.re,sample.reBytes,s->source,s->snapshot},
            {sample.f0,sample.f0Bytes,s->source,s->snapshot},expected) ||
        !sample.matches(board.port.lease,expected,s->source,s->snapshot)) return false;
    board.expected=expected;
    board.port.sup=*s;
    return true;
}
extern "C" bool plr_tfa_join(Playback *play,const PlrAudioLease *l) {
    if (!board.staged || !l || !board.same(*l) || !play) return false;
    if (!board.generation()) return true; // Reserved, still muted.
    if (board.attempted) return board.bound==play && play->phase==Playback::Armed &&
        play->sharesLease(*l) && board.port.held();
    board.attempted=true;
    return board.bind(*play);
}
extern "C" void plr_tfa_end() {
    if (!board.staged) return;
    // Called AFTER transport.stop(): mute confirmation precedes pin release.
    if (board.port.opened && !board.port.reset()) return; // Keep contested pins quarantined.
    board.port.close();
    board={};
}
} // namespace plraudio::tfa
