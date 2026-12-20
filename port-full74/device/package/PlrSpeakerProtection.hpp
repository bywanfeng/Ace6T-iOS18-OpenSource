// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrAudioControl.hpp"

namespace plraudio {
// This is the file representation, independent of the number of DSP values.
// The owner must select it from same-handset evidence before opening a session.
enum class F0Storage : unsigned { Single, C11SingleZeroTail };
// A reading is a paired observation, not an authorization flag. The provider
// must bind this handset's calibration to its channel and boot. Never use
// the DTS nominal value or infer Re25 from the OTP chip variant register.
struct SpeakerCalibration {
    struct Channel {
        uint64_t session;
        unsigned address, milliOhm;
    } channel[2];
    // C11 libopluspal validateReAndF0 (0x120648) uses OPEN intervals.
    // The staged payloadMultiCmd format carries ONE F0 for instance 0.
    // In this mode dev_idx 0 supplies the limits for the pair. The
    // provider must query those actual limits. Reject multi-F0 records,
    // never truncate them to fit this message or use a nominal value.
    unsigned f0Count, hertz, minHertz, maxHertz;
    F0Storage storage=F0Storage::Single;
    bool valid(uint64_t session) const {
        if (storage!=F0Storage::Single &&
            (storage!=F0Storage::C11SingleZeroTail || minHertz!=150 || maxHertz!=1900)) return false;
        if (!session || f0Count!=1 || !minHertz || maxHertz>4096 ||
            hertz<=minHertz || hertz>=maxHertz || hertz<300 || hertz>1322) return false;
        for (unsigned i=0;i<2;++i) {
            const auto &c=channel[i];
            if (c.session!=session || c.address!=0x34+i || c.milliOhm<=5100 || c.milliOhm>=7300)
                return false;
        }
        return true;
    }
    static void be24(uint8_t *p, unsigned v) {
        p[0]=static_cast<uint8_t>(v>>16);
        p[1]=static_cast<uint8_t>(v>>8);
        p[2]=static_cast<uint8_t>(v);
    }
    // Both the stock ACDB default and the reference board's late override
    // contain a Re25 command. Replace BOTH in the private program copy only.
    // Parse the APM parameter list, never scan arbitrary binary coefficients.
    bool apply(Program &program, uint64_t session) const {
        if (!valid(session) || program.phase!=Program::Staged || program.count!=21 ||
            program.viCount!=6 || program.used>sizeof(program.storage)) return false;
        uint8_t *initial=nullptr,*late=nullptr;
        unsigned end=0;
        for (unsigned i=0;i<program.count;++i) {
            const auto &c=program.commands[i];
            if (c.offset!=end || c.bytes>program.used-end) return false;
            uint8_t *wire=program.storage+end;
            end+=c.bytes;
            GprPacket p{};
            if (gpr_decode(wire,c.bytes,&p) || p.size!=c.bytes ||
                p.header_bytes!=GPR_HEADER_BYTES || p.payload_bytes<16) return false;
            if (p.src_port!=route::kSpeakerPort || p.dst_port!=GPR_PORT_APM ||
                p.opcode!=route::kConfig) continue;
            uint8_t *d=wire+GPR_HEADER_BYTES;
            uint32_t h[4];
            __builtin_memcpy(h,d,sizeof(h));
            if (h[0] || h[1] || h[2] || h[3]!=p.payload_bytes-16) return false;
            for (unsigned pos=16;pos<p.payload_bytes;) {
                const unsigned span=route::Plan::record(d+pos,p.payload_bytes-pos);
                if (!span) return false;
                __builtin_memcpy(h,d+pos,sizeof(h));
                uint8_t *v=d+pos+16;
                pos+=span;
                if (h[0]!=Ace6tSpeaker::kTfaProtection) continue;
                if (h[1]==0x1800b941) {
                    if (initial || h[2]!=12 || __builtin_memcmp(v,"\0\x81\x05",3)) return false;
                    initial=v+3;
                } else if (h[1]==0x1800b921 && h[2]!=8) {
                    if (!initial || late || h[2]!=28 || __builtin_memcmp(v,"\0\x80\x15\0\0\x02\0\x81\x1c",9) ||
                        __builtin_memcmp(v+12,"\0\0\x03\0\x81\x05",6)) return false;
                    late=v;
                }
            }
        }
        if (end!=program.used || !initial || !late) return false;
        for (unsigned i=0;i<2;++i) {
            const unsigned q16=(channel[i].milliOhm*65536u)/1000u;
            be24(initial+3*i,q16);
            be24(late+18+3*i,q16);
        }
        be24(late+9,hertz*2048u);
        return true;
    }
};

// C.11 libopluspal stores fixed-width, space-padded decimal records at
// dev_idx * 10. Parse a pinned in-memory copy only, never open a partition.
// This verifies the format independently of origin, which the owner must
// confirm for this device, channel pair and immutable capture.
namespace calibration {
struct Slice {
    const char *bytes;
    size_t length;
    uint64_t source, snapshot;
};
struct Layout {
    struct Channel {unsigned address,index;} channels[2];
    uint64_t source,snapshot,session;
    unsigned instance,f0Count,lowHz,highHz;
    F0Storage storage=F0Storage::Single;
};

inline bool decimal(const char *p,unsigned &out) {
    unsigned n=0,j=0;
    while (j<10 && p[j]==' ') ++j;
    if (j==10 || p[j]<'1' || p[j]>'9') return false;
    for (;j<10;++j) {
        if (p[j]<'0' || p[j]>'9') return false;
        const auto d=static_cast<unsigned>(p[j]-'0');
        if (n>(INT32_MAX-d)/10u) return false;
        n=n*10+d;
    }
    out=n;
    return true;
}

// Cannot infer file ownership, dev_idx mapping, age, F0 mode or channel
// identity from the decimal records themselves. Require a separate source
// descriptor. Only the single-F0, two-device PLR graph is covered here.
inline bool decode(const Layout &d,Slice re,Slice f0,plraudio::SpeakerCalibration &out) {
    out={};
    if (!d.source || !d.snapshot || !d.session || !re.bytes || !f0.bytes ||
        re.source!=d.source || f0.source!=d.source ||
        re.snapshot!=d.snapshot || f0.snapshot!=d.snapshot ||
        d.instance || d.f0Count!=1 || re.length!=20) return false;
    // C.11 legacy PAL reads dev_idx 0 in single-F0 mode. The observed
    // two-slot persist file carries a canonical decimal zero in slot 1.
    // Require that whole field and an explicit layout. Never infer single
    // mode from a zero or silently accept a truncated multi-F0 record.
    if (d.storage==F0Storage::C11SingleZeroTail) {
        if (f0.length!=20 || __builtin_memcmp(f0.bytes+10,"         0",10)) return false;
    } else if (d.storage!=F0Storage::Single || f0.length!=10) return false;
    plraudio::SpeakerCalibration value{};
    value.storage=d.storage;
    value.f0Count=d.f0Count;
    value.minHertz=d.lowHz;
    value.maxHertz=d.highHz;
    if (!decimal(f0.bytes,value.hertz)) return false;
    unsigned seen=0;
    for (const auto &c:d.channels) {
        if (c.index>=2 || c.address!=0x34+c.index || (seen&(1u<<c.index))) return false;
        seen|=1u<<c.index;
        auto &slot=value.channel[c.index];
        slot.session=d.session; slot.address=c.address;
        if (!decimal(re.bytes+c.index*10,slot.milliOhm)) return false;
    }
    if (seen!=3 || !value.valid(d.session)) return false;
    out=value;
    return true;
}

struct Snapshot {
    Layout layout;
    uint64_t leaseKey;
    char re[20],f0[20];
    unsigned reBytes,f0Bytes;
    bool matches(const PlrAudioLease &l,const SpeakerCalibration &expected,
                 uint64_t source,uint64_t snapshot) const {
        if (!leaseKey || leaseKey!=l.key || layout.session!=l.epoch ||
            source!=layout.source || snapshot!=layout.snapshot || layout.storage!=expected.storage ||
            reBytes>sizeof(re) || f0Bytes>sizeof(f0)) return false;
        SpeakerCalibration parsed{};
        if (!decode(layout,{re,reBytes,source,snapshot},{f0,f0Bytes,source,snapshot},parsed)) return false;
        if (!expected.valid(l.epoch) || parsed.minHertz!=expected.minHertz ||
            parsed.maxHertz!=expected.maxHertz || parsed.hertz!=expected.hertz) return false;
        for (unsigned i=0;i<2;++i)
            if (parsed.channel[i].milliOhm!=expected.channel[i].milliOhm) return false;
        return true;
    }
};
} // namespace calibration

// Group 0 at the C.11 PAL boundary, not a GPR wire format. The board
// records completed results in order even between consumer polls. Missing
// data, a broken sequence or either damage bit disqualifies the session.
// A successful status reply alone never substitutes for live VI telemetry.
struct SpeakerFeedback {
    uint64_t session,sequence,frames[2],frameTime[2];
    unsigned faults;
    bool invalid;
    bool ingest(uint64_t epoch,uint64_t number,const uint8_t *cmd,unsigned bytes,
                int rc,const uint8_t *reply,unsigned n) {
        if (!session || epoch!=session) return false; // detached producer
        if (invalid || !number || number!=sequence+1 || rc || bytes!=4 || !cmd ||
            cmd[0] || cmd[1]!=0x80 || cmd[2]!=0x8d || cmd[3] || !reply || n!=8) {
            invalid=true;
            return false;
        }
        sequence=number;
        // C.11 sb5_5 RX emits two BE24 words. Reading resets the
        // change latch, so a persistent fault can set only current.
        // Bytes 6 and 7 of the PAL buffer are not another status word.
        faults|=(unsigned(reply[2]|reply[5])>>1)&3;
        return !faults;
    }
    bool current(uint64_t epoch,uint64_t end,const SpeakerFeedback &prior) const {
        if (!epoch || session!=epoch || invalid || !sequence || sequence<prior.sequence ||
            faults || prior.faults || prior.invalid || (prior.session && prior.session!=session)) return false;
        // Track the acquisition timestamp, never the callback/poll time.
        for (unsigned i=0;i<2;++i)
            if (!frames[i] || !frameTime[i] || frameTime[i]>end || end-frameTime[i]>10 ||
                frames[i]<prior.frames[i] || frameTime[i]<prior.frameTime[i] ||
                (frames[i]==prior.frames[i] && frameTime[i]!=prior.frameTime[i])) return false;
        return true;
    }
};

struct SpeakerHealth {
    uint64_t session, stamp, viStamp;
    unsigned address;
    uint16_t revision, control, flags0, flags1, manager, flags3;
    bool viActive, withinThermalLimit, watchdogArmed;

    // Status polarities follow the C11 tfa986x_tfa_status implementation.
    // OTDS/UVDS/OVDS are active-low. Don't clear sticky bits in a health read.
    bool good(uint64_t epoch, uint64_t now, unsigned index, bool enabled, unsigned preEnable) const {
        if (index>=2 || !epoch || session!=epoch || address!=0x34+index || revision!=0x9866 ||
            !stamp || stamp>now || now-stamp>10 || !viStamp || viStamp>now || now-viStamp>10 ||
            !viActive || !withinThermalLimit || !watchdogArmed) return false;
        // A sticky POR invalidates a previously programmed profile. No W1C.
        // C11 tfa_dev_get_state distinguishes 0 (off), 8 (init) and 9
        // (operating). It does not prove a universal pre-enable state.
        // Require a separately verified per-channel value from the owner.
        if (!enabled && (!preEnable || preEnable>15 || preEnable==8)) return false;
        // PWDN, I2CR, AMPE, bypass UVP/OCP. CLKS, PLLS, TDMERR,
        // TDMLUTER, SWS, AMPS, clipping. No pending sync or brownout.
        return (control&0x0c0b)==(enabled?8:0) && (flags0&0x807f)==0x000e &&
               (flags1&0x1787)==(enabled?0x0681:0x0081) && !(flags3&3) &&
               !(manager&0x2000) && (manager&15)==(enabled?9u:preEnable);
    }
    // Separate quiescence from VI/PLL health: clocks can go away after mute.
    bool off(uint64_t epoch, uint64_t begin, uint64_t end, unsigned index) const {
        return index<2 && epoch && session==epoch && address==0x34+index &&
               revision==0x9866 && begin && stamp>=begin && stamp<=end && end-stamp<=10 &&
               (control&0x0b)==1 && !(manager&0x200f) && !(flags1&0x600);
    }
    template<class Read>
    bool readRegisters(unsigned index, Read read) {
        revision=0;
        if (index>1) return false;
        const uint8_t addr=static_cast<uint8_t>(0x34+index);
        address=addr;
        // Keep invalid samples ineligible even if a caller loses the I/O error.
        uint16_t id=0;
        const bool ok=read(addr,0x00,control) && read(addr,0x10,flags0) &&
            read(addr,0x11,flags1) && read(addr,0x12,manager) &&
            read(addr,0x13,flags3) && read(addr,0x03,id);
        if (ok) revision=id;
        return ok;
    }
};
}
