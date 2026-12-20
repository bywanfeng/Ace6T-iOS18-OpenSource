// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrAudioLease.h"
#include "PlrAudioRoute.hpp"

namespace plraudio {
static_assert(sizeof(PlrAudioLease)==64 && PlrAudioPcmBytes==kSlots*kSlotBytes+3*4096 &&
              PlrAudioRpcBytes==0x83000+0x40000+3*4096, "C11 audio pool contract");

// The same thread owns all three ADSP channels. Requests only negotiate
// remote storage, never spend an intent or send a dummy RPC to obtain one.
struct Intent {
    enum Phase : unsigned { Idle, Fifo, Waiting, Available, Denied, Expired, Lost, Invalid };
    Phase phase;
    QcomGlinkChannel *peer;
    uint32_t sent;
    uint64_t start;
    uint16_t local, remote;
    bool closed;
    static void state(void *p, QcomGlinkChannel *channel, int up) {
        auto &self=*static_cast<Intent *>(p);
        if (!up && self.peer==channel) self.closed=true;
    }
    void begin(QcomGlink &link, uint64_t now) {
        *this={};
        if (link.broken || !link.version_agreed) { phase=Lost; return; }
        for (auto &c:link.channel) {
            if (!c.used || !c.up || __builtin_memcmp(c.name,"fastrpcglink-apps-dsp",sizeof("fastrpcglink-apps-dsp"))) continue;
            if (peer || !c.remote_open || !c.open_acked || c.client.state ||
                c.client.receive || c.context || c.intent_asked) { phase=Invalid; return; }
            peer=&c;
        }
        if (!peer) { phase=Lost; return; }
        start=now;
        local=peer->lcid;
        remote=peer->rcid;
        peer->context=this;
        peer->client.state=state;
        phase=Fifo;
    }
    void close() {
        if (peer && peer->context==this && peer->client.state==state) {
            peer->client.state=nullptr;
            peer->context=nullptr;
        }
        peer=nullptr;
        phase=Lost;
    }
    template<class Request>
    void poll(QcomGlink &link, uint64_t now, Request request) {
        if (phase!=Fifo && phase!=Waiting && phase!=Available) return;
        if (closed || link.broken || !link.version_agreed || !peer || !peer->up ||
            !peer->remote_open || peer->lcid!=local || peer->rcid!=remote ||
            peer->context!=this || peer->client.state!=state) { phase=Lost; return; }
        if (phase==Available) return; // No payload send in this profile.
        if (now<start || now-start>2000) { phase=Expired; return; }
        if (peer->intent_reply==QcomGlinkIntentDenied) { phase=Denied; return; }
        // A grant ACK alone does not provide a buffer. Reject duplicate
        // IDs rather than accounting the same storage twice.
        bool available=false;
        for (unsigned i=0;i<QCOM_GLINK_MAX_REMOTE_INTENTS;++i) {
            const auto &it=peer->remote[i];
            if (!it.valid) continue;
            for (unsigned j=0;j<i;++j)
                if (peer->remote[j].valid && peer->remote[j].id==it.id) { phase=Invalid; return; }
            if (!it.busy && it.size>=40) available=true;
        }
        if (available) { phase=Available; return; }
        if (phase!=Fifo) return;
        const int rc=request(&link,peer);
        if (rc==QcomGlinkOk) { ++sent; phase=Waiting; }
        else if (rc!=QcomGlinkAgain) phase=Invalid;
    }
};

inline bool tfaProfile(const uint8_t *p, unsigned n) {
    if (!p || n!=608 || __builtin_memcmp(p,"TFA42\0" "2\0",8)) return false;
    for (unsigned i=8;i<n;i+=6) {
        uint16_t f[3];
        __builtin_memcpy(f,p+i,sizeof(f));
        if (f[0]>0xdf || !f[1] || (f[2]&~f[1]) || (!f[0] && (f[1]&11))) return false;
    }
    return route::crc(p,n)==0xa7a794c5u;
}

// APM commands are serialized. Build the entire protected program in AP
// memory first, inserting VI prepare/start before the speaker is opened.
// No command can be sent by this class. Transport code must commit a
// successful send before a (generation, token, route, opcode) reply counts.
struct Program {
    enum Phase : unsigned { Empty, Building, Staged, Sending, AwaitingReply, Running, Failed };
    static constexpr uint32_t kPrepare=0x01001001, kStart=0x01001002;
    struct Command { uint32_t offset, bytes; };
    Command commands[24];
    uint8_t storage[16384];
    unsigned count, used, viCount, index;
    uint64_t epoch, deadline;
    uint32_t next;
    Phase phase;
    bool viRunning, prepared;
    void reset() {
        count=used=viCount=index=0;
        epoch=deadline=next=0;
        phase=Building;
        viRunning=prepared=false;
    }
    bool fail() {
        phase=Failed;
        viRunning=prepared=false;
        return false;
    }
    bool add(const uint8_t *p, uint32_t n) {
        if (count>=24 || n>sizeof(storage)-used) return fail();
        if (p!=storage+used) __builtin_memcpy(storage+used,p,n);
        commands[count++]={used,n};
        used+=n;
        return true;
    }
    bool lifecycle(uint32_t client, const uint32_t *table, uint32_t bytes) {
        GprPacket p{};
        p.src_domain=GPR_DOMAIN_APPS; p.dst_domain=GPR_DOMAIN_ADSP;
        p.src_port=client; p.dst_port=GPR_PORT_APM;
        for (unsigned i=0;i<2;++i) {
            p.opcode=i?kStart:kPrepare;
            const uint32_t n=gpr_encode(storage+used,static_cast<uint32_t>(sizeof(storage))-used,&p,table,bytes);
            if (!n || !add(storage+used,n)) return fail();
        }
        return true;
    }
    bool record(const uint8_t *wire, uint32_t n) {
        using namespace route;
        GprPacket p{};
        if (phase!=Building || !wire || gpr_decode(wire,n,&p)!=GprOk || p.size!=n ||
            p.header_bytes!=GPR_HEADER_BYTES || p.src_domain!=GPR_DOMAIN_APPS ||
            p.dst_domain!=GPR_DOMAIN_ADSP || !p.dst_port ||
            (p.src_port!=kViPort && p.src_port!=kSpeakerPort)) return fail();
        if (p.src_port==kViPort) {
            if (viCount || count>=4 || p.opcode!=(count?kConfig:kOpen)) return fail();
        } else if (!viCount) {
            if (count!=4 || p.opcode!=kOpen || p.dst_port!=GPR_PORT_APM ||
                !lifecycle(kViPort,Ace6tSpeaker::kViGraphs,sizeof(Ace6tSpeaker::kViGraphs))) return fail();
            viCount=count;
        } else if (p.opcode!=kConfig) return fail();
        return add(wire,n);
    }
    bool seal(unsigned packets, unsigned records) {
        if (phase!=Building || !viCount || packets!=17 || records!=133 || count!=packets+2 ||
            !lifecycle(route::kSpeakerPort,Ace6tSpeaker::kProtectedGraphs,sizeof(Ace6tSpeaker::kProtectedGraphs)))
            return fail();
        phase=Staged;
        return true;
    }
    // Only a separate, authorized audio-domain owner with its own mapping,
    // clock and module receipts may start this program. R63 installs none.
    bool start(uint64_t session, uint32_t firstToken) {
        if (phase!=Staged || !session || !firstToken || firstToken>UINT32_MAX-count) return false;
        epoch=session; next=firstToken; phase=Sending;
        return true;
    }
    const uint8_t *packet(uint64_t session, unsigned &n) {
        n=0;
        if (phase!=Sending || epoch!=session || index>=count || (index>=viCount && !viRunning))
            return nullptr;
        const auto &c=commands[index];
        auto *p=storage+c.offset;
        __builtin_memcpy(p+16,&next,sizeof(next));
        prepared=true;
        n=c.bytes;
        return p;
    }
    bool commit(uint64_t session, uint32_t token, uint64_t now) {
        if (!prepared || phase!=Sending || session!=epoch || token!=next || now>UINT64_MAX-2000) return false;
        prepared=false;
        phase=AwaitingReply;
        deadline=now+2000;
        return true;
    }
    bool tick(uint64_t session, uint64_t now) {
        if (session!=epoch || phase!=AwaitingReply) return false;
        return now>=deadline-2000 && now<=deadline ? true : fail();
    }
    bool reply(uint64_t session, uint64_t now, const uint8_t *wire, unsigned n) {
        if (!tick(session,now) || !wire || index>=count) return false;
        GprPacket p{},q{};
        uint32_t opcode=0,result=0;
        const auto &c=commands[index];
        if (gpr_decode(wire,n,&p)!=GprOk || p.size!=n || p.header_bytes!=GPR_HEADER_BYTES ||
            p.payload_bytes!=8 || gpr_basic_result(&p,&opcode,&result) ||
            gpr_decode(storage+c.offset,c.bytes,&q)!=GprOk || p.token!=next || opcode!=q.opcode ||
            p.src_port!=q.dst_port || p.dst_port!=q.src_port ||
            p.src_domain!=GPR_DOMAIN_ADSP || p.dst_domain!=GPR_DOMAIN_APPS) return false;
        if (result) return fail();
        ++index; ++next;
        if (index==viCount) viRunning=true;
        phase=index==count?Running:Sending;
        return true;
    }
};
}
