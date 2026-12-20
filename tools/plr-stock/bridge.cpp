// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-only ABI shim. Execute the real kernel decoder and APM builder without
// I/O, callbacks, a board owner or a hardware transport. No authorization.
#if defined(KERNEL) || !defined(__APPLE__)
#error macOS offline test only
#endif
#include <cstring>
#ifdef R64_READER
// Keep both inline implementations distinct at link time.
#define plraudio old_audio
#endif
#include "PlrSpeakerProtection.hpp"
using namespace plraudio;

#ifdef R64_READER
extern "C" int prior_read(const char *re,const char *f0,unsigned bytes) {
    SpeakerCalibration cal{};
    calibration::Layout d{{{0x34,0},{0x35,1}},1,2,3,0,1,150,1900};
    return calibration::decode(d,{re,20,1,2},{f0,bytes,1,2},cal);
}
#else
// Context IDs belong only to this synchronous host fixture. No binding
// claim about the origin or age of the underlying factory measurement.
extern "C" int replay_pair(const char *re,unsigned rn,const char *f0,unsigned fn,
        unsigned mode,unsigned count,unsigned change,const uint8_t *graphs,
        unsigned graphBytes,uint8_t *out) {
    calibration::Layout d{{{0x34,0},{0x35,1}},1,2,3,0,count,150,1900};
    d.storage=static_cast<F0Storage>(mode);
    SpeakerCalibration cal{};
    if (!calibration::decode(d,{re,rn,1,2},{f0,fn,1,2},cal)) return 0;
    if (rn>20 || fn>20) return -1;
    calibration::Snapshot snap{};
    snap.layout=d; snap.leaseKey=4; snap.reBytes=rn; snap.f0Bytes=fn;
    std::memcpy(snap.re,re,rn); std::memcpy(snap.f0,f0,fn);
    PlrAudioLease lease{};
    lease.key=4; lease.epoch=3;
    switch (change) {
        case 0: break;
        case 1: snap.layout.storage=F0Storage::Single; snap.f0Bytes=10; break;
        case 2: ++snap.layout.session; break;
        case 3: snap.f0[19]='1'; break;
        case 4: ++snap.leaseKey; break;
        case 5: ++snap.layout.source; break;
        case 6: ++snap.layout.snapshot; break;
        case 7: snap.layout.f0Count=2; break;
        case 8: snap.f0Bytes=21; break;
        case 9: snap.re[9]^=1; break;
        case 10: snap.f0[9]^=1; break;
        case 11: ++snap.layout.highHz; break;
        default: return -1;
    }
    if (!snap.matches(lease,cal,1,2)) return 0;
    if (!graphBytes) return 1;
    Program p{};
    p.reset();
    route::Plan plan{};
    if (plan.build(4096,[&](const route::File &f,uint8_t *buf){
                if (f.bytes>graphBytes) return 1;
                std::memcpy(buf,graphs,f.bytes);
                graphs+=f.bytes; graphBytes-=f.bytes; return 0;
            },[&](const uint8_t *b,unsigned n){ return p.record(b,n); }) ||
        graphBytes || !p.seal(plan.packets,plan.records) || !cal.apply(p,3)) return -2;

    // Export only the two distinct calibration record payloads in memory.
    unsigned found=0;
    for (unsigned i=0;i<p.count;++i) {
        const auto &cmd=p.commands[i];
        GprPacket packet{};
        if (gpr_decode(p.storage+cmd.offset,cmd.bytes,&packet)) return -3;
        if (packet.src_port!=route::kSpeakerPort || packet.opcode!=route::kConfig) continue;
        auto *data=packet.payload;
        for (unsigned off=16; off<packet.payload_bytes;) {
            auto size=route::Plan::record(data+off,packet.payload_bytes-off);
            if (!size) return -4;
            uint32_t h[4]; std::memcpy(h,data+off,16);
            auto *v=data+off+16;
            if (h[0]==Ace6tSpeaker::kTfaProtection && h[1]==0x1800b941 && h[2]==12) {
                if (found&1) return -5;
                std::memcpy(out,v+3,6); found|=1;
            }
            if (h[0]==Ace6tSpeaker::kTfaProtection && h[1]==0x1800b921 && h[2]==28) {
                if (found&2) return -6;
                std::memcpy(out+6,v+18,6); std::memcpy(out+12,v+9,3); found|=2;
            }
            off+=size;
        }
    }
    return found==3 ? 1 : -7;
}
#endif
