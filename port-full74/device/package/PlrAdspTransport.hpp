// SPDX-License-Identifier: BSD-2-Clause-Patent
// AMDB schema follows the PLR110 CAPI-v3 records and Ace6tAdsp.cpp
// (zhangxucheng018/UniXNU-ace6t-ios27 a92ee1d81f45e6dbebe28abe8bc8429e75587d9c).
#pragma once
#include "PlrAdspRpc.hpp"
#include "PlrPlayback.hpp"

namespace plraudio {
namespace adsp {
struct Manager {
    enum Step:unsigned { Idle,Register,LoadTx,UnloadTx,LoadRx,UnloadRx,Ready,Failed };
    static constexpr unsigned reg=0x0100101e,load=0x01001020,loaded=0x02001008,unload=0x01001022;
    struct Entry {
        uint16_t interfaceType,version;
        uint32_t type,id;
        uint16_t fileLength,tagLength;
        uint32_t result;
        char names[36];
    };
    struct Registration {
        uint32_t header[4],domain,count,version;
        Entry entries[2];
    };
    static_assert(sizeof(Entry)==56 && sizeof(Registration)==140);
    Step step;
    uint32_t token,client,command,lo,hi,sent,ignored,result;
    uint64_t deadline;
    bool pending;
    unsigned index() const { return step==LoadRx || step==UnloadRx ? 1 : 0; }
    unsigned encode(uint8_t *wire,unsigned capacity) {
        if (step==Idle || step>=Ready || pending) return 0;
        GprPacket p{};
        p.src_domain=GPR_DOMAIN_APPS; p.dst_domain=GPR_DOMAIN_ADSP;
        p.src_port=client=step==Register ? 0x2005u : route::kViPort;
        p.dst_port=3; p.token=token;
        if (step==Register) {
            const Registration message{{0,0,0,124},GPR_DOMAIN_ADSP,2,1,{
                {2,3,2,modules[1].id,21,14,0,"libtfadsp_sb5_5_rx.so" "capi_tfadsp_rx"},
                {2,3,2,modules[0].id,21,14,0,"libtfadsp_sb5_5_tx.so" "capi_tfadsp_tx"}}};
            p.opcode=command=reg;
            return gpr_encode(wire,capacity,&p,&message,sizeof(message));
        }
        const bool drop=step==UnloadTx || step==UnloadRx;
        if (drop && !lo && !hi) return 0;
        const uint32_t message[]={0,0,0,24,GPR_DOMAIN_ADSP,0,1,modules[index()].id,lo,hi};
        p.opcode=command=drop?unload:load;
        return gpr_encode(wire,capacity,&p,message,sizeof(message));
    }
    bool fail(unsigned rc) { step=Failed; result=rc; return false; }
    bool pump(QcomGlink &g,QcomGlinkChannel *c,uint64_t now) {
        if (step==Ready) return true;
        if (step==Failed) return false;
        if (!c || !c->up || g.broken || now>UINT64_MAX-3000) return fail(EPIPE);
        if (step==Idle) {
            if (token>UINT32_MAX-6) return fail(EOVERFLOW);
            step=Register; ++token; deadline=now+2000;
        }
        if (now>deadline) return fail(ETIMEDOUT);
        if (pending) return true;
        uint8_t wire[164];
        const unsigned n=encode(wire,sizeof(wire));
        if (!n || c->intent_reply==QcomGlinkIntentDenied) return fail(EPROTO);
        const int rc=qcom_glink_send(&g,c,wire,n);
        if (rc==QcomGlinkAgain) return true;
        if (rc!=QcomGlinkOk) return fail(EIO);
        ++sent; pending=true; deadline=now+3000;
        return true;
    }
    void reply(const uint8_t *wire,unsigned n,uint64_t now) {
        GprPacket p{};
        if (step==Failed || !pending || !wire || gpr_decode(wire,n,&p)!=GprOk ||
            p.header_bytes!=GPR_HEADER_BYTES || p.size!=n || p.src_domain!=GPR_DOMAIN_ADSP ||
            p.dst_domain!=GPR_DOMAIN_APPS || p.src_port!=3 || p.dst_port!=client || p.token!=token) {
            ++ignored; return;
        }
        if (now>deadline || now>UINT64_MAX-2000) { fail(ETIMEDOUT); return; }
        uint32_t op=0,rc=0;
        if (command==load && p.opcode==loaded && p.payload_bytes==24 &&
            word(p.payload)==GPR_DOMAIN_ADSP && word(p.payload+8)==1 &&
            word(p.payload+12)==modules[index()].id) {
            rc=word(p.payload+4); lo=word(p.payload+16); hi=word(p.payload+20);
            if (!rc && !lo && !hi) { fail(EPROTO); return; }
        } else if (p.payload_bytes==8 && !gpr_basic_result(&p,&op,&rc) && op==command &&
                   (command!=load || rc)) {
            lo=hi=0;
        } else { ++ignored; return; }
        if (rc) { fail(rc); return; }
        ++token; pending=false; deadline=now+2000;
        step=Step(unsigned(step)+1);
    }
};

// Only the existing ADSP worker touches this state. The FIFO callback records
// a result and never polls recursively. The next owner tick runs the send.
struct Transport {
    enum State:unsigned { Off,FileError,Prepared,NoOwner,Starting,Registering,Online,Lost };
    State state;
    Libraries libraries;
    Rpc rpc;
    Manager amdb;
    PlrAudioLease bound;
    Playback *play;
    Program *program;
    QcomGlinkChannel *channel,*gpr;
    QcomGlinkClient previous;
    uint16_t rpcId,gprId;
    uint64_t (*clock)();
    uint64_t last;
    static QcomGlinkChannel *router(QcomGlink &link) {
        QcomGlinkChannel *found=nullptr;
        for (auto &c:link.channel) {
            if (!c.used || !c.up || !c.remote_open || !c.open_acked ||
                __builtin_memcmp(c.name,"adsp_apps",sizeof("adsp_apps"))) continue;
            if (found) return nullptr;
            found=&c;
        }
        return found;
    }
    static bool distinct(const QcomGlinkChannel &c) {
        for (unsigned i=0;i<QCOM_GLINK_MAX_REMOTE_INTENTS;++i) {
            if (!c.remote[i].valid) continue;
            for (unsigned j=0;j<i;++j)
                if (c.remote[j].valid && c.remote[i].id==c.remote[j].id) return false;
        }
        return true;
    }
    bool consistent() const {
        return play && play->sharesLease(bound) && validGrant(rpc.grant,bound);
    }
    static void event(void *p,QcomGlinkChannel *c,int up) {
        auto &d=*static_cast<Transport*>(p);
        if (c==d.gpr && d.previous.state) d.previous.state(nullptr,c,up);
        if (!up && (c==d.channel || c==d.gpr)) d.state=Lost;
    }
    static void receive(void *p,QcomGlinkChannel *c,const uint8_t *wire,uint32_t n) {
        auto &d=*static_cast<Transport*>(p);
        if (d.state<Starting || d.state>=Lost || !c || c->context!=p) return;
        const uint64_t now=d.clock();
        if (now<d.last || !d.consistent() || !d.rpc.live()) { d.state=Lost; return; }
        if (c==d.channel && c->rcid==d.rpcId) d.rpc.receive(wire,n,now);
        if (c!=d.gpr || c->rcid!=d.gprId) return;
        if (d.state==Registering) d.amdb.reply(wire,n,now);
        else if (d.state==Online)
            d.play->receive(*d.program,d.rpc.grant.epoch,now,wire,n);
    }
    void stop() {
        if (play) play->stop();
        if (channel && channel->context==this && channel->client.receive==receive) {
            channel->context=nullptr; channel->client={};
        }
        if (gpr && gpr->context==this && gpr->client.receive==receive) {
            gpr->context=nullptr; gpr->client=previous;
        }
        // No release of an outstanding mapping on timeout. The owner keeps
        // the pages pinned until DSP quiescence and verified teardown.
#if defined(KERNEL) && defined(__arm64__)
        if (rpc.grant.generation) (void)domain::plr_adsp_dma_withdraw(rpc.grant.generation);
#endif
        channel=gpr=nullptr; play=nullptr; program=nullptr;
        rpc.grant={}; bound={};
    }
    void reset() {
        stop();
        const auto serial=rpc.seq;
        const auto token=amdb.token;
        rpc={}; rpc.seq=serial;
        amdb={}; amdb.token=token?token:0x60000000;
        state=Off; libraries.valid=0;
    }
    template<typename Read>
    bool prepare(QcomGlink &link,uint64_t (*time)(),Read read) {
        if (state!=Off || !time || !router(link)) return false;
        clock=time;
        state=libraries.prepare(read)?Prepared:FileError;
        return state==Prepared;
    }
    bool bind(QcomGlink &link,Intent &intent,Program &route,Playback &playback,
              const PlrAudioLease &lease,uint64_t now) {
        auto *r=router(link);
        auto *c=intent.peer;
        if (!r || r->context || !c || r==c || r->rcid==c->rcid || c->context!=&intent ||
            c->client.state!=Intent::state || c->client.receive || !distinct(*r) || !distinct(*c) ||
            intent.closed || !c->up || !c->open_acked || !c->remote_open ||
            c->rcid!=intent.remote || c->lcid!=intent.local || route.phase!=Program::Staged)
            return false;
        RpcGrant grant{};
        if (!acquireRpc(lease,grant)) { state=NoOwner; return true; }
        if (!playback.sharesLease(lease)) {
            playback.stop();
            return false;
        }
        if (!rpc.attach(grant,lease,libraries,now)) return false;
        bound=lease;
        intent.close();
        last=now;
        play=&playback; program=&route;
        channel=c; gpr=r; previous=r->client;
        rpcId=c->rcid; gprId=r->rcid;
        r->context=c->context=this;
        r->client=c->client={event,receive};
        state=Starting;
        return true;
    }
    void tick(QcomGlink &link,Intent &intent,Program &route,Playback &playback,
              const PlrAudioLease &lease,uint64_t now,bool lost) {
        if (state==Off || state==FileError) return;
        if (state==NoOwner) {
            // The GLINK credit can predate exclusive SMMU ownership. Keep
            // the session inert until publication and then recheck both
            // channels, the EFI lease, mappings and the pending intent.
            if (lost || link.broken || !link.version_agreed || intent.closed ||
                intent.phase!=Intent::Available) state=Lost;
            else if (!__atomic_load_n(&domain::owner,__ATOMIC_ACQUIRE)) return;
            else state=Prepared;
        }
        if (lost || link.broken || !link.version_agreed) state=Lost;
        if (state==Prepared && intent.phase>=Intent::Denied) state=Lost;
        if (state==Prepared) {
            if (intent.phase!=Intent::Available) return;
            if (!bind(link,intent,route,playback,lease,now)) state=Lost;
            if (state==NoOwner) return;
        }
        if (state!=Lost && (now<last || play!=&playback || program!=&route ||
            __builtin_memcmp(&lease,&bound,sizeof(bound)) || !consistent() ||
            !channel || !gpr || gpr->context!=this ||
            channel->context!=this || channel->rcid!=rpcId || gpr->rcid!=gprId ||
            channel->client.receive!=receive || gpr->client.receive!=receive ||
            !gpr->up || !gpr->remote_open || !gpr->open_acked ||
            !channel->remote_open || !channel->open_acked || !distinct(*gpr) || !distinct(*channel) ||
            !rpc.pump(link,channel,now))) state=Lost;
        last=now;
        if (state==Starting && rpc.phase==Rpc::Waiting && rpc.call.state==Call::Sent) state=Registering;
        if (state==Registering) {
            if (!amdb.pump(link,gpr,now)) state=Lost;
            else if (amdb.step==Manager::Ready) state=Online;
        }
        if (state==Online && (!rpc.live() ||
            !playback.progress(route,link,gpr,rpc.grant.epoch,now,true))) state=Lost;
        if (state==Lost && (play || route.phase!=Program::Failed)) {
            stop();
            route.fail();
        }
    }
};
} // namespace adsp
} // namespace plraudio
