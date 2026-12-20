// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrSpeakerProtection.hpp"

namespace plraudio {
// These are the generated kernel service's real entry points, kept out of
// the active owner until a board provider can satisfy the entire contract.
extern "C" bool ace6t_audio_publish(uint32_t);
extern "C" void ace6t_audio_retire();
extern "C" bool plr_audio_stage_period(uint8_t *,unsigned,unsigned,Receipt *);
extern "C" bool plr_audio_complete_period(Receipt);

struct PlaybackHal {
    bool (*publish)(uint32_t);
    void (*retire)();
    bool (*stage)(uint8_t *,unsigned,unsigned,Receipt *);
    bool (*complete)(Receipt);
    static PlaybackHal kernel() {
        return {ace6t_audio_publish,ace6t_audio_retire,plr_audio_stage_period,plr_audio_complete_period};
    }
};

// Internal capability on the single serialized ADSP owner. No boot argument
// or userspace selector can create one. All callbacks are bounded, must
// reject stale owners and must not recursively poll GLINK. In particular,
// mapped() checks the active SMMU/VMID lease and fault state, not just EFI.
// Quarantine pins all pages until DSP quiescence is independently proven.
struct PlaybackBoard {
    void *ctx;
    uint64_t (*clockMs)(void *); // Same monotonic clock as progress().
    unsigned preEnable[2]; // Measured per chip after mute, before AMPE.
    PlrAudioLease lease;
    uint64_t physical, device;
    uint8_t *pcm;
    unsigned pcmBytes;
    SpeakerCalibration calibration;
    uint64_t sourceId,snapshotId;
    // Copy only from a pinned same-handset record on the serial owner.
    // This is not a filesystem read and must never block on the I/O path.
    bool (*records)(void *,const PlrAudioLease &,plraudio::calibration::Snapshot &);
    bool (*mapped)(void *,uint64_t,uint64_t,uint64_t,uint64_t,const void *,unsigned);
    bool (*clean)(void *,uint64_t,const void *,unsigned);
    bool (*sample)(void *,uint64_t,unsigned,SpeakerHealth &);
    // Nonblocking snapshot of the owner's latched PAL and per-channel VI state.
    bool (*feedback)(void *,uint64_t,SpeakerFeedback &);
    bool (*enable)(void *,uint64_t,unsigned);
    bool (*powerDown)(void *,uint64_t,unsigned);
    bool (*resetPair)(void *,uint64_t);
    void (*quarantine)(void *,uint64_t);
    bool (*standby)(void *,uint64_t) = nullptr;
    bool valid(uint64_t epoch) const {
        if (!ctx || !epoch || !lease.key || lease.epoch!=epoch || lease.tag!=PLR_AUDIO_TAG ||
            lease.crc!=plrAudioCrc(&lease) || !lease.rawCount || lease.rawCount!=lease.finalCount ||
            lease.rawCount>2048 || lease.flags!=PlrAudioAll || !plrAudioLayout(&lease) ||
            !pcm || (reinterpret_cast<uintptr_t>(pcm)&4095) || pcmBytes!=kSlots*kSlotBytes ||
            reinterpret_cast<uintptr_t>(pcm)>UINTPTR_MAX-pcmBytes ||
            physical!=plrAudioRpcBase(&lease)+PlrAudioPcmOffset ||
            device!=0x118000000ULL || !calibration.valid(epoch) ||
            !clockMs || !mapped || !clean || !feedback || !sample || !enable || !powerDown || !resetPair || !quarantine) return false;
        for (unsigned v:preEnable)
            if (!v || v>15 || v==8) return false;
        plraudio::calibration::Snapshot observed{};
        return records && records(ctx,lease,observed) &&
               observed.matches(lease,calibration,sourceId,snapshotId) &&
               mapped(ctx,epoch,lease.key,physical,device,pcm,pcmBytes);
    }
};

class Playback {
public:
    enum Phase : unsigned { Idle, Armed, Map, Clock, Graph, Monitor, Live, Drain,
                            SpeakerStop, SpeakerClose, ViStop, ViClose, Unmap, Release, Closed, Failed };
    static constexpr uint32_t kMemory=0x2002, kPrm=2, kMap=0x0100100c, kUnmap=0x0100100d;
    static constexpr uint32_t kOn=0x0100100f, kOff=0x01001010, kMapped=0x02001001,
                              kRequested=0x02001002, kReleased=0x02001003;
    static constexpr uint32_t kStop=0x01001003, kClose=0x01001004;
    static constexpr uint32_t kWrite=0x0400100a, kDone=0x05001004;
    Phase phase;
    unsigned offMask;
    bool resetConfirmed;
    uint64_t completed;
private:
    struct Period {
        Receipt ticket;
        uint64_t sentAt;
        uint32_t token;
        bool finished;
    } queue[kSlots];
    PlaybackBoard board;
    PlaybackHal hal;
    Program *routeProgram;
    QcomGlinkChannel *channel;
    uint64_t lastHealth;
    SpeakerFeedback priorFeedback;
    uint64_t session,last,waitingSince,blockedSince,lastWrite;
    uint32_t cursor,handle,producer;
    uint16_t lcid,rcid;
    unsigned head,depth;
    bool prepared,published,enabled,waiting,blocked,shutdown;
    uint8_t packet[96];

    bool powerOff() {
        if (!session || shutdown) return offMask==3 || resetConfirmed;
        shutdown=true;
        // Never short-circuit the second chip. Board callbacks perform
        // AMPE clear, PWDN and readback. A failed readback requires reset.
        // powerDown must already wait for bounded quiescence. Independently
        // sample both after both calls, before retiring VI and clocks.
        unsigned attempted=0;
        for (unsigned i=0;i<2;++i)
            if (board.powerDown(board.ctx,session,0x34+i)) attempted|=1u<<i;
        const uint64_t begin=board.clockMs(board.ctx);
        SpeakerHealth pair[2]{};
        for (unsigned i=0;i<2;++i)
            if (!board.sample(board.ctx,session,i,pair[i])) attempted&=~(1u<<i);
        const uint64_t end=board.clockMs(board.ctx);
        if (begin>=last && end>=begin && end-begin<=10) {
            for (unsigned i=0;i<2;++i)
                if (pair[i].off(session,begin,end,i)) offMask|=attempted&(1u<<i);
        }
        if (offMask!=3) resetConfirmed=board.resetPair(board.ctx,session);
        enabled=false;
        if (published) { published=false; hal.retire(); }
        return offMask==3;
    }
    bool fail() {
        if (phase==Failed) return false;
        phase=Failed;
        if (session) {
            powerOff();
            if (routeProgram) routeProgram->fail();
            board.quarantine(board.ctx,session);
        }
        return false;
    }
    bool checkPair(uint64_t now) {
        // One poll can contain multiple independent acquisitions (pre-fill,
        // immediately before enable, then verify both enabled parts). Start
        // the sample budget on each read, not at entry to the outer poll.
        // While live the previous completed check still bounds total time.
        const uint64_t begin=board.clockMs(board.ctx);
        if (begin<now || begin<lastHealth) return false;
        SpeakerHealth pair[2]{};
        for (unsigned i=0;i<2;++i)
            if (!board.sample(board.ctx,session,i,pair[i])) return false;
        SpeakerFeedback fb{};
        if (!board.feedback(board.ctx,session,fb)) return false;
        const uint64_t end=board.clockMs(board.ctx);
        if (!fb.current(session,end,priorFeedback)) return false;
        if (end<begin || end-begin>10 || (enabled && (!lastHealth || end-lastHealth>10))) return false;
        for (unsigned i=0;i<2;++i)
            if (!pair[i].good(session,end,i,enabled,board.preEnable[i])) return false;
        priorFeedback=fb;
        lastHealth=end;
        return true;
    }
    bool timely(uint64_t now) {
        if (now<last || (waiting && now-waitingSince>2000) ||
            (blocked && now-blockedSince>(phase==Live?80u:2000u)) ||
            (depth && now-queue[head].sentAt>80)) return fail();
        last=now;
        return true;
    }
    unsigned encode(uint32_t src,uint32_t dst,uint32_t op,const void *data,unsigned bytes) {
        GprPacket p{};
        p.src_domain=GPR_DOMAIN_APPS; p.dst_domain=GPR_DOMAIN_ADSP;
        p.src_port=src; p.dst_port=dst; p.token=cursor; p.opcode=op;
        return gpr_encode(packet,sizeof(packet),&p,data,bytes);
    }
    // Map only the three PCM pages, never the SMMU tables that follow.
    unsigned control() {
        using namespace Ace6tSpeaker;
        const uint32_t map[]={0x10003,4,static_cast<uint32_t>(board.device),
                              static_cast<uint32_t>(board.device>>32),board.pcmBytes};
        const uint32_t on[]={0,0,0,36,kPrm,0x0800102c,20,0,1,0x102,48000u*2u*32u,1,0};
        const uint32_t off[]={0,0,0,24,kPrm,0x0800102c,8,0,1,0x102};
        switch (phase) {
        case Map: return encode(kMemory,GPR_PORT_APM,kMap,map,sizeof(map));
        case Clock: return encode(route::kSpeakerPort,kPrm,kOn,on,sizeof(on));
        case SpeakerStop: case SpeakerClose:
            return encode(route::kSpeakerPort,GPR_PORT_APM,phase==SpeakerStop?kStop:kClose,
                          kProtectedGraphs,sizeof(kProtectedGraphs));
        case ViStop: case ViClose:
            return encode(route::kViPort,GPR_PORT_APM,phase==ViStop?kStop:kClose,kViGraphs,sizeof(kViGraphs));
        case Unmap: return encode(kMemory,GPR_PORT_APM,kUnmap,&handle,sizeof(handle));
        case Release: return encode(route::kSpeakerPort,kPrm,kOff,off,sizeof(off));
        default: return 0;
        }
    }
    int send(QcomGlink &link,uint64_t now,const uint8_t *data,unsigned n) {
        if (!cursor || cursor==UINT32_MAX || !data || !n) return QcomGlinkArgument;
        // The same remote ID must never authorize two outstanding buffers.
        for (unsigned i=0;i<QCOM_GLINK_MAX_REMOTE_INTENTS;++i) {
            const auto &r=channel->remote[i];
            if (r.valid) for (unsigned j=0;j<i;++j)
                if (channel->remote[j].valid && channel->remote[j].id==r.id) return QcomGlinkCorrupt;
        }
        const int rc=qcom_glink_send(&link,channel,data,n);
        if (rc==QcomGlinkAgain) {
            if (channel->intent_reply==QcomGlinkIntentDenied) return QcomGlinkNotOpen;
            if (!blocked) { blocked=true; blockedSince=now; }
        } else if (rc==QcomGlinkOk) {
            blocked=false;
            ++cursor;
        }
        return rc;
    }
    bool receivePeriod(const GprPacket &p) {
        if (p.src_port!=Ace6tSpeaker::kShmem || p.dst_port!=route::kSpeakerPort) return false;
        for (unsigned j=0;j<depth;++j) {
            const unsigned idx=(head+j)%kSlots;
            auto &slot=queue[idx];
            if (slot.token!=p.token || slot.finished) continue;
            uint32_t op=0,result=0;
            if (!gpr_basic_result(&p,&op,&result)) {
                if (op==kWrite && result) return fail();
                return false; // A basic OK is not WRITE_DONE_V2.
            }
            if (p.opcode!=kDone) return false;
            uint32_t done[8];
            if (p.payload_bytes!=sizeof(done)) return fail();
            __builtin_memcpy(done,p.payload,sizeof(done));
            if (done[0]!=idx*kSlotBytes || done[1] || done[2]!=handle || done[3] ||
                done[4] || done[5] || done[6] || done[7]) return fail();
            slot.finished=true;
            return true;
        }
        return false;
    }
    bool pauseOutput(uint64_t now) {
        if (!board.standby) return drain(session);
        if (depth || prepared || blocked || !board.standby(board.ctx,session)) return fail();
        enabled=false;
        producer=0;
        // Keep the live HAL publication and protected graph only if both
        // parts confirm the muted, clocked state and feedback is current.
        return checkPair(now) || fail();
    }
    bool pump(QcomGlink &link,uint64_t now) {
        while (depth && queue[head].finished) {
            if (!hal.complete(queue[head].ticket)) return fail();
            ++completed;
            head=(head+1)%kSlots;
            --depth;
        }
        // Verify the producer before reusing a blocked ticket. If the
        // producer closed/restarted it cannot inherit an earlier slot.
        if (depth) {
            Receipt current{};
            if (!hal.stage(nullptr,0,0,&current) || current.epoch!=producer ||
                current.frame!=queue[head].ticket.frame) return fail();
        }
        for (unsigned work=0;work<kSlots && depth<kSlots;++work) {
            const unsigned idx=(head+depth)%kSlots;
            auto &slot=queue[idx];
            auto *dst=board.pcm+idx*kSlotBytes;
            if (!prepared) {
                Receipt lead{};
                // Prime only when starting a producer. Requiring three
                // periods on every refill strands the end of a short clip.
                if (!depth) {
                    if (!hal.stage(nullptr,0,0,&lead))
                        return !enabled || now-lastWrite<=80 || pauseOutput(now);
                    if (producer && lead.epoch!=producer)
                        return board.standby && enabled ? pauseOutput(now) : fail();
                    if (!producer) {
                        Receipt tail{};
                        if (!hal.stage(nullptr,0,kSlots-1,&tail)) return true;
                        if (tail.epoch!=lead.epoch || tail.frame!=lead.frame+(kSlots-1)*kPeriod)
                            return fail();
                    }
                }
                Receipt ticket{};
                if (!hal.stage(dst,kSlotBytes,depth,&ticket)) return depth?true:fail();
                if (!ticket.epoch || (depth && (ticket.epoch!=producer ||
                    ticket.frame!=queue[head].ticket.frame+depth*kPeriod)) ||
                    (!depth && (ticket.epoch!=lead.epoch || ticket.frame!=lead.frame)))
                    return fail();
                slot={ticket,0,cursor,false};
                if (!board.clean(board.ctx,session,dst,kPeriodBytes)) return fail();
                prepared=true;
            }
            Receipt valid{};
            if (!hal.stage(nullptr,0,depth,&valid) || valid.epoch!=slot.ticket.epoch ||
                valid.frame!=slot.ticket.frame || slot.token!=cursor) return fail();
            const uint32_t write[]={idx*kSlotBytes,0,handle,kPeriodBytes,0,0,0,0,0,0,0};
            const auto n=encode(route::kSpeakerPort,Ace6tSpeaker::kShmem,kWrite,write,sizeof(write));
            const int rc=send(link,now,packet,n);
            if (rc==QcomGlinkAgain) return true;
            if (rc!=QcomGlinkOk) return fail();
            if (!enabled) {
                if (!checkPair(now)) return fail();
                for (unsigned i=0;i<2;++i)
                    if (!board.enable(board.ctx,session,0x34+i)) return fail();
                enabled=true;
                if (!checkPair(now)) return fail();
            }
            lastWrite=slot.sentAt=now;
            producer=slot.ticket.epoch;
            prepared=false;
            ++depth;
        }
        return true;
    }
public:
    // Preserve token non-reuse across a restart on the same GLINK channel.
    // A quarantined binding needs an independently quiesced owner before reuse.
    void reset() {
        stop();
        const uint32_t prior=cursor;
        *this={};
        cursor=prior?prior:0x80000000u;
    }
    void stop() {
        if (session && phase!=Closed && phase!=Failed) fail();
    }
    bool install(const uint8_t *profile,unsigned n) {
        if (phase!=Idle || !tfaProfile(profile,n)) return false;
        phase=Armed;
        return true;
    }
    bool bind(uint64_t epoch,const PlaybackBoard &b,PlaybackHal h) {
        if (phase!=Armed || session || !h.publish || !h.retire || !h.stage || !h.complete ||
            !b.valid(epoch)) return false;
        session=epoch; board=b; hal=h;
        return true;
    }
    // A new reservation can replace the same boot's earlier pool. A
    // matching epoch alone does not bind the control and audio streams.
    bool sharesLease(const PlrAudioLease &l) const {
        static_assert(sizeof(PlrAudioLease)==64, "no padding in the EFI receipt");
        return !session || (session==l.epoch &&
            !__builtin_memcmp(&board.lease,&l,sizeof(l)));
    }
    bool drain(uint64_t epoch) {
        if (!epoch || epoch!=session || phase!=Live) return false;
        if (!powerOff()) return fail();
        // HAL was retired before waiting for the DSP. Drain the wire only.
        phase=Drain;
        prepared=blocked=false;
        return true;
    }
    bool progress(Program &p,QcomGlink &link,QcomGlinkChannel *gpr,uint64_t epoch,
                  uint64_t now,bool registered) {
        if (phase==Failed) return false;
        if (!session || phase==Closed) return true;
        if (epoch!=session) return false;
        if (phase==Armed && !registered) return true;
        if (!registered || !board.valid(epoch) || !gpr || !gpr->up || !gpr->used || !gpr->open_acked ||
            !gpr->remote_open || !link.version_agreed || link.broken ||
            __builtin_memcmp(gpr->name,"adsp_apps",sizeof("adsp_apps")) || !timely(now)) return fail();
        if (phase==Armed) {
            bool owned=false;
            for (const auto &c:link.channel) if (&c==gpr) owned=true;
            if (!owned || !board.calibration.apply(p,epoch)) return fail();
            routeProgram=&p;
            channel=gpr; lcid=gpr->lcid; rcid=gpr->rcid;
            phase=Map;
        }
        if (channel!=gpr || lcid!=gpr->lcid || rcid!=gpr->rcid || routeProgram!=&p ||
            p.phase==Program::Failed) return fail();
        if (waiting) return true;
        if (phase==Monitor) {
            if (!p.viRunning || p.phase!=Program::Running || !checkPair(now) ||
                !hal.publish(Ace6tAudioLive)) return fail();
            published=true;
            phase=Live;
            // No producer could have submitted PCM before publication.
            // Revalidate it on the next turn instead of reading 12 registers
            // twice consecutively while the GLINK worker is occupied.
            return true;
        }
        if (phase==Live) {
            if (!p.viRunning || p.phase!=Program::Running || !checkPair(now)) return fail();
            return pump(link,now);
        }
        if (phase==Drain) {
            while (depth && queue[head].finished) { head=(head+1)%kSlots; --depth; }
            if (depth) return true;
            phase=SpeakerStop;
        }
        unsigned n=0;
        const uint8_t *wire=packet;
        if (phase==Graph) wire=p.packet(epoch,n);
        else n=control();
        const auto rc=send(link,now,wire,n);
        if (rc==QcomGlinkAgain) return true;
        if (rc!=QcomGlinkOk || (phase==Graph && !p.commit(epoch,cursor-1,now))) return fail();
        waiting=true;
        waitingSince=now;
        return true;
    }
    bool receive(Program &p,uint64_t epoch,uint64_t now,const uint8_t *wire,unsigned n) {
        if (!session || epoch!=session || routeProgram!=&p || phase==Failed || phase==Closed || !wire)
            return false;
        GprPacket a{};
        if (gpr_decode(wire,n,&a) || a.size!=n || a.header_bytes!=GPR_HEADER_BYTES ||
            a.src_domain!=GPR_DOMAIN_ADSP || a.dst_domain!=GPR_DOMAIN_APPS || !timely(now)) return false;
        if (phase==Live || phase==Drain) return receivePeriod(a);
        if (!waiting || a.token!=cursor-1) return false;
        if (phase==Graph) {
            if (!p.reply(epoch,now,wire,n)) return p.phase==Program::Failed?fail():false;
            if (p.phase==Program::Running) phase=Monitor;
            waiting=false;
            return true;
        }
        GprPacket q{};
        if (gpr_decode(packet,sizeof(packet),&q) || a.src_port!=q.dst_port || a.dst_port!=q.src_port)
            return false;
        uint32_t op=0,result=0;
        if (!gpr_basic_result(&a,&op,&result)) {
            if (a.payload_bytes!=8 || op!=q.opcode) return false;
            if (result) return fail();
            if (phase==Map || phase==Clock || phase==Release) return false;
        } else if (phase==Map && a.opcode==kMapped && a.payload_bytes==4) {
            __builtin_memcpy(&handle,a.payload,4);
            if (!handle) return fail();
        } else if (((phase==Clock && a.opcode==kRequested) || (phase==Release && a.opcode==kReleased))
                    && a.payload_bytes==8) {
            __builtin_memcpy(&result,a.payload+4,4);
            if (result) return fail();
        } else return false;
        waiting=false;
        if (phase==Clock && !p.start(epoch,cursor)) return fail();
        if (phase==ViStop) p.viRunning=false;
        if (phase==Unmap) handle=0;
        phase=static_cast<Phase>(static_cast<unsigned>(phase)+1);
        return true;
    }
};
}
