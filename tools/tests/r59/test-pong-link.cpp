// SPDX-License-Identifier: BSD-2-Clause-Patent
// RAM-only, no device, no firmware, no network, no subscriber data.
#include "mpss-fixtures.hpp"
#include "PlrMpssPong.hpp"
#include <algorithm>

using detail::u16;
using detail::u32;
struct Ring {
    uint32_t head,tail;
    uint8_t bytes[16384];
    PlrMpssGlinkFifo fifo() {return {&head,&tail,bytes,sizeof bytes};}
};
static Bytes request(uint16_t transaction,uint16_t msg,const Bytes &tlvs={}) {
    Bytes b{0};
    word(b,transaction);word(b,msg);word(b,uint16_t(tlvs.size()));append(b,tlvs);
    return b;
}
struct Rig {
    Ring a,b;
    PlrMpssGlink local,remote;
    PongTransport owner;
    uint8_t pool[Link::kStorage];
    PlrMpssGlinkChannel *other;
    unsigned kicks,up,down,added,removed,retired,accepted,txAllowed;
    uint32_t gone,lastLocal,lastPort;
    bool block,attemptRecursive,rawRecursive;
    std::vector<Bytes> sent;
    Bytes last;
    static void kick(void *ctx) {++static_cast<Rig *>(ctx)->kicks;}
    static void deliver(void *ctx,PlrMpssGlinkChannel *,const uint8_t *data,uint32_t n) {
        static_cast<Rig *>(ctx)->sent.emplace_back(data,data+n);
    }
    static bool permit(void *ctx,uint32_t svc,uint32_t,uint32_t node,uint32_t,
                       const void *data,uint32_t n) {
        auto &r=*static_cast<Rig *>(ctx);
        CHECK(node==peer);
        if (r.block) return false;
        if (r.rawRecursive) {
            const auto command=request(7,0x2e);
            CHECK(pong_modem_qrtr_send(&r.owner.qrtr,client,peer,service,command.data(),7)==EPERM);
        }
        if (svc==26 && n==18 && u32(static_cast<const uint8_t *>(data)+14)!=6) return false;
        ++r.txAllowed;
        return true;
    }
    static void changed(void *ctx,const PongQrtrServer *s,bool add) {
        auto &r=*static_cast<Rig *>(ctx);
        CHECK(s->node==peer);
        ++(add ? r.added : r.removed);
    }
    static bool receive(void *ctx,uint32_t to,uint32_t node,uint32_t port,const void *data,uint32_t n) {
        auto &r=*static_cast<Rig *>(ctx);
        CHECK(node==peer);
        ++r.accepted;r.lastLocal=to;r.lastPort=port;
        const auto *p=static_cast<const uint8_t *>(data);
        r.last.assign(p,p+n);
        if (r.attemptRecursive) CHECK(r.owner.send(to,node,port,data,n)==EAGAIN);
        return true;
    }
    static void linked(void *ctx,bool online) {
        auto &r=*static_cast<Rig *>(ctx);
        ++(online ? r.up : r.down);
    }
    static void clientGone(void *ctx,uint32_t port) {
        auto &r=*static_cast<Rig *>(ctx);++r.retired;r.gone=port;
    }
    PongHooks hooks() {return {this,permit,changed,receive,linked,0x6000,64,clientGone};}
    void step() {
        CHECK(owner.poll());
        CHECK(plr_mpss_glink_poll(&remote)>=0);
    }
    void inject(const Bytes &b) {
        CHECK(plr_mpss_glink_send(&remote,other,b.data(),uint32_t(b.size()))==0);
        step();
    }
    void fragment(const Bytes &p,unsigned offset,unsigned n,unsigned intent=1) {
        CHECK(b.head==b.tail && offset+n<=p.size());
        Bytes raw(16);
        put32(raw,0,(offset?12:9)|(uint32_t(other->lcid)<<16));
        put32(raw,4,intent);put32(raw,8,n);put32(raw,12,uint32_t(p.size()-offset-n));
        raw.insert(raw.end(),p.begin()+offset,p.begin()+offset+n);
        while (raw.size()&7u) raw.push_back(0);
        for (auto v:raw) {b.bytes[b.head]=v;b.head=(b.head+1)&16383;}
    }
    void setup() {
        CHECK(!owner.poll() && !owner.online());
        CHECK(!owner.attach(local,ap,peer,hooks(),true));
        plr_mpss_glink_init(&local,a.fifo(),b.fifo(),kick,this);
        plr_mpss_glink_init(&remote,b.fifo(),a.fifo(),kick,this);
        CHECK(!owner.attach(local,ap,peer,hooks()));
        CHECK(!owner.attach(local,ap,ap,hooks(),true));
        auto h=hooks();h.allow=nullptr;
        CHECK(!owner.attach(local,ap,peer,h,true));
        CHECK(!a.head && !b.head && local.next_lcid==1);
        CHECK(owner.attach(local,ap,peer,hooks(),true));
        static PongTransport duplicate{};
        CHECK(!duplicate.attach(local,ap,peer,hooks(),true));
        CHECK(!owner.attach(local,ap,peer,hooks(),true));
        const PlrMpssGlinkClient callbacks{nullptr,deliver};
        other=plr_mpss_glink_channel(&remote,"IPCRTR",17408,10,pool,&callbacks,this,0);
        CHECK(other);
        for(unsigned i=0;i<16;++i) step();
        CHECK(owner.open && !owner.online() && sent.size()==1 && kicks);
        CHECK(u32(sent[0].data()+4)==2 && u32(sent[0].data()+24)==kBroadcast);
        inject(control(2,11,1,service,peer+1));
        CHECK(!owner.online() && !up && owner.rejected==1);
        inject(control(2));
        CHECK(owner.online() && up==1 && owner.generation && sent.size()==2);
        CHECK(u32(sent.back().data()+4)==10);
        inject(control(2));
        CHECK(sent.size()==2 && up==1);
        CHECK(pong_modem_qrtr_start(&owner.qrtr)==EPERM);
    }
    int send(uint32_t local,uint32_t port,const Bytes &v) {
        return owner.send(local,peer,port,v.data(),uint32_t(v.size()));
    }
    void tests() {
        inject(control(4));inject(control(4,2,1,service+1));
        inject(control(4,3,1,service+2));inject(control(4,26,1,service+3));
        CHECK(added==4 && owner.qrtr.server_count==4);
        auto spoof=control(4);put32(spoof,44,peer+1);inject(spoof);
        inject(control(5,11,2,service));
        CHECK(!removed && owner.qrtr.server_count==4);
        inject(control(4,0x2f,1,service+4));
        CHECK(added==5 && owner.endpoint(service+4)->service==0x2f);
        const auto dpm=request(3,0x20);
        CHECK(send(0x5004,service+4,dpm)==EPERM);
        CHECK(pong_modem_qrtr_send(&owner.qrtr,0x6000,peer,service+4,dpm.data(),7)==EPERM);
        const auto read=request(1,kCardStatus);
        CHECK(send(client,service+1,read)==EPERM);
        CHECK(send(client,service,request(0,kCardStatus))==EPERM);
        CHECK(send(client,service,request(1,0x20))==EPERM);
        CHECK(send(client,service,request(1,kCardStatus,{1,2,3}))==EPERM);
        CHECK(send(0x5003,service+2,request(2,0x45))==EPERM);
        const auto write=request(2,0x2e);
        CHECK(pong_modem_qrtr_send(&owner.qrtr,0x6000,peer,service+1,write.data(),7)==EPERM);
        CHECK(pong_modem_qrtr_send(&owner.qrtr,0x7000,peer,service,read.data(),7)==EPERM);
        block=true;CHECK(send(client,service,read)==EPERM);block=false;
        CHECK(sent.size()==2 && !txAllowed);
        for (auto &i:owner.channel->remote) i.busy=1;
        CHECK(send(client,service,read)==EAGAIN);
        CHECK(!owner.slot(client,service,1,false));
        for (auto &i:owner.channel->remote) i.busy=0;
        CHECK(!send(client,service,read));
        CHECK(send(client,service,read)==EAGAIN);
        step();step();
        CHECK(sent.back().size()==40 && u32(sent.back().data()+20)==7);
        auto response=report(0x2f,cards({card(7)}),1);
        put32(response,16,1);
        auto wrong=response;put32(wrong,8,peer+1);inject(wrong);
        wrong=response;put32(wrong,28,client+1);inject(wrong);
        wrong=response;put32(wrong,16,0);wrong[33]=3;inject(wrong);
        wrong=qmi(2,1,kCardStatus,{2,4,0,0});inject(wrong);
        CHECK(!accepted && owner.slot(client,service,1,false));
        CHECK(owner.qrtr.flow_response_consumed==0);
        step();
        for (auto &i:owner.channel->remote) i.busy=1;
        const unsigned previous=sent.size();
        fragment(response,0,19);step();CHECK(!accepted);
        fragment(response,19,unsigned(response.size()-19));step();
        CHECK(accepted==1 && last==Bytes(response.begin()+32,response.end()));
        CHECK(sent.size()==previous && owner.qrtr.resume_count>=1);
        for (auto &i:owner.channel->remote) i.busy=0;
        step();
        const auto *ack=sent.back().data();
        CHECK(u32(ack+4)==7 && u32(ack+12)==client && u32(ack+24)==peer);
        CHECK(u32(ack+28)==service && u32(ack+36)==ap && u32(ack+40)==client);
        CHECK(owner.qrtr.resume_count==0 && owner.qrtr.resumes);
        inject(response);CHECK(accepted==1); // stale duplicate
        CHECK(std::all_of(owner.storage,owner.storage+Link::kStorage,[](auto x){return !x;}));
        CHECK(!send(0x5002,service+1,request(3,0x25)));
        CHECK(!send(0x130,service+2,request(4,0x24)));
        CHECK(!send(0x5004,service+3,request(5,0x21)));
        Bytes ep{0x10,8,0,4,0,0,0,7,0,0,0};
        CHECK(send(0x5004,service+3,request(6,0x21,ep))==EPERM);
        ep[7]=6;CHECK(!send(0x5004,service+3,request(6,0x21,ep)));
        ep[3]=3;CHECK(send(0x5004,service+3,request(7,0x21,ep))==EPERM);
        step();step();
        auto resume=control(7);
        put32(resume,12,service+2);put32(resume,24,ap);put32(resume,28,0x130);
        put32(resume,36,peer);put32(resume,40,service+2);inject(resume);
        CHECK(owner.qrtr.flow_resumed==1);
        auto reply=qmi(2,4,0x24,failure);put32(reply,12,service+2);put32(reply,28,0x130);
        inject(reply);
        CHECK(accepted==2 && lastLocal==0x130 && lastPort==service+2);
        owner.forget(0x5002,service+1,3);
        CHECK(!owner.slot(0x5002,service+1,3,false));
        inject(control(5,26,1,service+3));
        CHECK(!owner.slot(0x5004,service+3,6,false) && removed==1);
        CHECK(owner.announce(4096,2,0x4003)==EPERM);
        CHECK(!owner.announce(4096,1,0x4003));
        CHECK(!owner.announce(14,1,0x102));
        step();CHECK(owner.announced==3);
        attemptRecursive=true;
        inject(packet(1,{0,1,0,0},peer,0x330,0x4003));
        CHECK(accepted==3 && lastLocal==0x4003);
        Bytes blockData(4004);blockData[1]=3;blockData[3]=1;
        CHECK(!send(0x4010,0x330,blockData));step();
        CHECK(sent.back().size()==4036);
        CHECK(!owner.retire(0x4010));step();
        CHECK(u32(sent.back().data()+4)==6 && u32(sent.back().data()+40)==0x4010);
        inject(control(6,0,0,0x330));
        CHECK(gone==0x330 && retired==1);
        inject(packet(1,request(2,1),peer,0x331,0x102));
        CHECK(accepted==4 && lastLocal==0x102);
        auto r=qmi(2,2,1,failure);
        CHECK(!send(0x102,0x331,Bytes(r.begin()+32,r.end())));step();
        CHECK(!owner.retire(0x102));step();
        CHECK(owner.announced==2 && owner.qrtr.local_count==1);
        CHECK(!send(client,service,request(9,kCardStatus)));
        step();step();
        Bytes largeBody=ok;
        append(largeBody,tlv(0x30,Bytes(17359,0x5a)));
        const auto large=qmi(2,9,kCardStatus,largeBody);
        CHECK(large.size()==17408);
        fragment(large,0,8192,10);step();
        fragment(large,8192,8192,10);step();
        CHECK(accepted==4);
        fragment(large,16384,1024,10);step();
        CHECK(accepted==5 && last==Bytes(large.begin()+32,large.end()));
        CHECK(std::all_of(owner.storage,owner.storage+Link::kStorage,[](auto x){return !x;}));
        const auto generation=owner.generation;
        const auto beforeBye=sent.size();
        inject(control(3));step();
        CHECK(sent.size()==beforeBye);
        CHECK(!owner.online() && down==1 && !owner.qrtr.server_count && !owner.announced);
        CHECK(owner.generation!=generation && !owner.qrtr.local_count);
        CHECK(send(client,service,read)==ENETDOWN);
        inject(control(2));inject(control(4));CHECK(up==2);
        inject(response);CHECK(accepted==5);
        step();fragment(response,1,8);
        CHECK(!owner.poll() && owner.broken && !owner.online() && down==2);
        CHECK(!owner.poll() && down==2);
    }
};
int main() {
    static Rig r{};
    r.setup();r.tests();
    static Rig independent{};
    independent.setup();
    CHECK(independent.owner.online() && !r.owner.online());
    independent.inject(control(4));
    independent.rawRecursive=true;
    CHECK(independent.send(client,service,request(1,kCardStatus))==EPERM);
    CHECK(independent.sent.size()==2 && independent.owner.broken);
    CHECK(!independent.owner.poll() && independent.down==1);
    independent.owner.stop();
    CHECK(!independent.owner.poll() && independent.down==1);
    std::printf("PASS Pong QRTR + MPSS GLINK RAM rings, %u checks, %zu owner bytes\n",
                checks,sizeof(PongTransport));
}
