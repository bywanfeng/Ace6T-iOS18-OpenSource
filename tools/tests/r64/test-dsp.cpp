// SPDX-License-Identifier: BSD-2-Clause-Patent
// Entirely in host RAM. The two C11 ELF files are read as bytes only.
#if defined(KERNEL) || defined(NDEBUG)
#error Assertions and host compiler required
#endif
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "PlrAdspTransport.hpp"
extern "C" int plr_audio_request_intent(QcomGlink *,QcomGlinkChannel *);
using namespace plraudio;
using namespace plraudio::adsp;
using Bytes=std::vector<uint8_t>;
namespace {
alignas(4096) uint8_t ram[dataBytes];
Transport d{};
Program jobs{};
Playback playback{};
Intent intent{};
QcomGlink link{};
QcomGlinkChannel *rpc,*gpr;
route::Plan plan{};
PlrAudioLease lease{};
domain::Binding proof{};
uint32_t th,tt,rh,rt;
uint8_t tx[16384],rx[16384];
uint64_t now;
bool current;
unsigned maint,translations;
std::string cache;
uint64_t timeMs(){return now;}
int readFile(const std::string &name,uint8_t *out,unsigned n) {
    auto *f=fopen(name.c_str(),"rb");
    if (!f) return ENOENT;
    const bool ok=fread(out,1,n,f)==n && fgetc(f)==EOF;
    fclose(f);
    return ok?0:EIO;
}
int library(const char *name,uint8_t *buf,unsigned n) {return readFile(cache+"/adsp/"+name,buf,n);}
void syncRange(const void *mem,size_t n) {
    const auto p=uintptr_t(mem);
    assert(current && p>=uintptr_t(ram) && n && p+n<=uintptr_t(ram+sizeof(ram)));
    ++maint;
}
void tick() { d.tick(link,intent,jobs,playback,lease,now,false); }
void push(const void *buf,unsigned n) {
    assert(rh+n<=sizeof(rx));
    memcpy(rx+rh,buf,n); rh+=n;
}
void credit(QcomGlinkChannel *c) {
    unsigned m[]={QCOM_GLINK_RX_DONE_W_REUSE|(unsigned(c->rcid)<<16),9};
    push(m,sizeof(m));
}
void inject(QcomGlinkChannel *c,const void *buf,unsigned n,bool release=true) {
    if (release) credit(c);
    unsigned h[]={9|(unsigned(c->rcid)<<16),1,n,0};
    push(h,sizeof(h)); push(buf,n); rh=alignUp(rh,8);
    assert(qcom_glink_poll(&link)>0); tt=th;
}
void response(uint64_t token,unsigned status=0,unsigned flags=0,unsigned size=24,bool release=true) {
    const unsigned msg[]={uint32_t(token),uint32_t(token>>32),status,flags,0,2};
    inject(rpc,msg,size,release);
}
void setup(bool binding=true) {
    d.reset(); playback.reset(); intent={}; jobs.reset();
    current=true; now=1000; maint=translations=0; th=tt=rh=rt=0;
    lease={PLR_AUDIO_TAG,12,34,0xbc000000,0xbd001000,PlrAudioPdBytes,PlrAudioPoolBytes,3,3,31,0};
    lease.crc=plrAudioCrc(&lease);
    proof={};
    proof.generation=7;
    proof.grant={12,34,lease.heap,plrAudioRpcBase(&lease),(4ULL<<56)|0x36100000,ram,dataBytes,
        [](const RpcGrant &g){return current && g.epoch==lease.epoch && g.key==lease.key;},syncRange,syncRange};
    proof.ownsHeap=[](void *,uint64_t gen,uint64_t h,unsigned n,uint32_t a,uint32_t b){
        return gen==7 && h==lease.heap && n==3*1024*1024 && a==22 && b==37;
    };
    proof.routes=[](void *,uint64_t gen,const uint16_t *s,unsigned n){
        return gen==7 && n==4 && s[0]==0x1004 && s[1]==0x1084 && s[2]==0x1044 && s[3]==0x1064;
    };
    proof.translate=[](void *,uint64_t gen,const uint8_t *p,uint64_t io,uint64_t pa){
        ++translations;
        const unsigned off=unsigned(p-ram);
        return gen==7 && off<dataBytes && io==0x36100000u+off && pa==plrAudioRpcBase(&lease)+off;
    };
    domain::owner=binding?&proof:nullptr;
    qcom_glink_init(&link,{&th,&tt,tx,sizeof(tx)},{&rh,&rt,rx,sizeof(rx)},[](void*){},nullptr);
    link.version_sent=link.version_agreed=1;
    QcomGlinkClient cb{};
    static uint8_t inbox[2][512];
    rpc=qcom_glink_channel(&link,"fastrpcglink-apps-dsp",128,4,inbox[0],&cb,nullptr,0);
    gpr=qcom_glink_channel(&link,"adsp_apps",512,1,inbox[1],&cb,nullptr,0);
    unsigned id=5;
    for (auto *c:{rpc,gpr}) {
        c->up=c->open_sent=c->open_acked=c->remote_open=1; c->rcid=id++;
        for(unsigned i=0;i<c->intent_count;++i)c->local[i].advertised=1;
    }
    gpr->remote[0]={9,4096,1,0};
    assert(d.prepare(link,timeMs,library));
    assert(!plan.build(4096,[](const route::File &f,uint8_t *buf){
        return readFile(cache+"/tfa/"+f.name,buf,f.bytes);
    },[](const uint8_t *p,unsigned n){return jobs.record(p,n);}));
    assert(jobs.seal(plan.packets,plan.records));
    intent.begin(link,now);
    intent.poll(link,now,plr_audio_request_intent);
    assert(th==8 && word(tx+4)==40 && intent.sent==1);
    const uint32_t ack[]={8|(5u<<16),1,5|(5u<<16),1,40,9};
    push(ack,sizeof(ack)); assert(qcom_glink_poll(&link)==2);
    intent.poll(link,++now,plr_audio_request_intent);
    assert(intent.phase==Intent::Available);
}
void checkRpc(unsigned at,unsigned method,unsigned handle) {
    assert(word(tx+at)==(9u|(unsigned(rpc->lcid)<<16)) && word(tx+at+8)==40);
    Wire w{};
    memcpy(&w,tx+at+16,sizeof(w));
    assert(w.handle==handle && w.scalar>>24==method && w.ctx==d.rpc.call.wire.ctx);
    assert(w.address==proof.grant.iova+(method==6?page:0) && w.bytes==page);
}
void complete(unsigned n=24) {
    response(d.rpc.call.wire.ctx,0,0,n);
    ++now; tick();
}
void connect() {
    const auto before=th;
    tick();
    assert(translations==195 && d.state==Transport::Starting);
    checkRpc(before,8,1);
    assert(!memcmp(ram+d.rpc.call.offset[1],"audiopd",8));
    Pair heap{}; memcpy(&heap,ram+d.rpc.call.offset[2],16);
    assert(heap.address==lease.heap && heap.length==lease.heapBytes);
    auto t=d.rpc.call.wire.ctx;
    response(t,0,2,24,false); response(t+1,0,0,12,false); response(t,0,0,8,false);
    tick();
    assert(d.rpc.early==1 && d.rpc.ignored==2 && d.rpc.sent==1);
    complete(12); checkRpc(th-56,5,7);
    complete(16); checkRpc(th-56,2,8);
    unsigned handle=0x123;
    memcpy(ram+d.rpc.call.offset[2],&handle,4);
    complete(); checkRpc(th-56,2,handle);
    complete();
    assert(d.state==Transport::Registering && d.amdb.sent==1 && d.rpc.sent==5);
    checkRpc(th-56-184,6,7);
    assert(word(tx+th-184+8)==164);
    GprPacket p{};
    assert(!gpr_decode(tx+th-184+16,164,&p) && p.opcode==Manager::reg && p.dst_port==3);
    assert(word(p.payload+16)==2 && word(p.payload+20)==2);
    assert(word(p.payload+36)==modules[1].id && word(p.payload+92)==modules[0].id);
}
void managerReply(bool stale=false,bool zero=false) {
    auto &a=d.amdb;
    GprPacket p{};
    p.src_domain=GPR_DOMAIN_ADSP; p.dst_domain=GPR_DOMAIN_APPS;
    p.src_port=3; p.dst_port=a.client; p.token=a.token-unsigned(stale);
    p.opcode=a.command==Manager::load?Manager::loaded:GPR_OP_BASIC_RESULT;
    unsigned result[]={GPR_DOMAIN_ADSP,0,1,modules[a.index()].id,zero?0u:0x5678,0};
    if(p.opcode==GPR_OP_BASIC_RESULT)result[0]=a.command;
    uint8_t packet[128];
    const unsigned n=gpr_encode(packet,sizeof(packet),&p,result,p.opcode==Manager::loaded?24:8);
    inject(gpr,packet,n,!stale); ++now; tick();
}
void arg(Bytes &v,const void *p,unsigned n) {
    size_t at=v.size();v.resize(at+4);memcpy(v.data()+at,&n,4);
    if (!p || !n) return;
    at=alignUp(unsigned(v.size()),8);
    v.resize(at+n);memcpy(v.data()+at,p,n);
}
void reverse(unsigned sc,const Bytes &v) {
    auto &c=d.rpc.call;
    assert(d.rpc.phase==Rpc::Waiting && c.state==Call::Sent && v.size()<=bodyBytes);
    unsigned h[]={42,apps,sc,unsigned(v.size())};
    memcpy(ram+page+c.offset[2],h,16); memcpy(ram+page+c.offset[3],v.data(),v.size());
    complete();
}
void fd(unsigned i) {
    Bytes v;
    uint32_t request[]={36,0,0,0,0};
    arg(v,request,20);arg(v,nullptr,0);arg(v,nullptr,0);
    arg(v,modules[i].name,22);arg(v,"rb",3);arg(v,nullptr,8);
    reverse(scalar(31,5,1),v);
    assert(d.rpc.phase==Rpc::Mapping);
    checkRpc(th-56,10,1);
    assert(!memcmp(ram+modules[i].offset,d.libraries.data(i),modules[i].length));
    uint64_t map=0x123400+i;
    memcpy(ram+d.rpc.call.offset[3],&map,8); complete();
    assert(d.rpc.mapped[i]==map && d.rpc.phase==Rpc::Waiting);
    assert(word(ram+replyOffset+8)==14+i && word(ram+replyOffset+12)==modules[i].length);
    v.clear(); uint32_t close[]={35,14+i};arg(v,close,8);reverse(scalar(31,1,0),v);
    checkRpc(th-56,11,1);
    assert(d.rpc.phase==Rpc::Unmapping); complete(); assert(!d.rpc.mapped[i]);
}
void stream() {
    Bytes v; arg(v,"",1);arg(v,modules[0].name,22);arg(v,"r",2);arg(v,nullptr,4);
    reverse(scalar(0,3,1),v);assert(d.rpc.streams==1);
    uint32_t read[]={14,64};
    v.clear();arg(v,read,8);arg(v,nullptr,8);arg(v,nullptr,64);
    reverse(scalar(4,1,2),v);
    assert(d.rpc.pos[0]==64 && !memcmp(ram+replyOffset+24,d.libraries.data(0),64));
    v.clear();arg(v,read,8);arg(v,nullptr,8);arg(v,nullptr,UINT32_MAX);
    reverse(scalar(4,1,2),v);
    assert(d.rpc.pos[0]==64 && word(ram+page+d.rpc.call.offset[0]+4)==14);
    v.clear();arg(v,read,4);reverse(scalar(3,1,0),v);assert(!d.rpc.streams);
}
}
int main(int argc,char **argv) {
    assert(argc==2);cache=argv[1];
    setup(false); tick(); tick();
    assert(d.state==Transport::NoOwner && !maint && th==8 && !d.rpc.sent);
    setup(); ++proof.grant.key; tick(); assert(d.state==Transport::NoOwner && !maint && th==8);
    setup(); proof.grant.iova+=1; tick(); assert(d.state==Transport::NoOwner && !maint);
    setup(); proof.routes=nullptr;tick(); assert(d.state==Transport::NoOwner && !maint);
    setup(); rpc->remote[1]=rpc->remote[0]; tick(); assert(d.state==Transport::Lost && !maint);
    setup();th=sizeof(tx)-8; tick();assert(!d.rpc.sent && d.rpc.call.state==Call::Pending);
    now+=2001;tick();assert(d.state==Transport::Lost && d.rpc.failure==ETIMEDOUT);
    puts("PASS absent/stale grant, unaligned IOVA, missing route, duplicate intent and FIFO timeout");
    setup(); connect(); managerReply(true);assert(d.amdb.ignored==1 && d.amdb.sent==1);
    managerReply(); assert(d.amdb.step==Manager::LoadTx);fd(0);managerReply();managerReply();
    assert(d.amdb.step==Manager::LoadRx);fd(1);managerReply();managerReply();stream();
    assert(d.state==Transport::Online && d.amdb.sent==5 && d.rpc.fdOpened==3 && d.rpc.fdClosed==3);
    assert(jobs.phase==Program::Staged && !playback.completed);
    printf("PASS C11 ACDB + ELFs, GLINK FastRPC=%u reverse=%u AMDB=%u, no PCM grant or graph TX\n",d.rpc.sent,d.rpc.reverse,d.amdb.sent);
    const uint64_t stale=d.rpc.call.wire.ctx;
    current=false;tick();assert(d.state==Transport::Lost && jobs.phase==Program::Failed);
    const unsigned revoked=maint;
    response(stale);tick();assert(revoked==maint && !rpc->context && !gpr->context);
    setup();tick();response(stale,0,0,24,false);tick();assert(d.rpc.ignored==1 && d.rpc.sent==1);
    complete();complete(); ram[32]^=1;complete();assert(d.state==Transport::Lost && d.rpc.failure==EPROTO);
    setup();connect();managerReply();managerReply(false,true);
    assert(d.state==Transport::Lost && d.amdb.result==EPROTO);
    setup();connect();
    for(unsigned i=0;i<12;++i) {
        Bytes bad(1+i,0xff);
        reverse(scalar(31,5,1),bad);
        assert(d.rpc.phase==Rpc::Waiting && word(ram+page+d.rpc.call.offset[0]+4)==14);
        assert(!d.rpc.fdOpened && !d.rpc.streams);
    }
    assert(d.rpc.reverse==12 && d.amdb.step==Manager::Register && d.amdb.pending);
    puts("PASS 12 consecutive malformed listener payloads, registration pending, no file opened");
    setup();connect();
    const auto oldCtx=d.rpc.call.wire.ctx;
    void *oldOwner=rpc->context;
    auto oldReceive=rpc->client.receive;
    void *replacement=&lease;
    rpc->context=replacement;
    tick();
    assert(d.state==Transport::Lost && rpc->context==replacement);
    const unsigned oldReply[]={uint32_t(oldCtx),uint32_t(oldCtx>>32),0};
    oldReceive(oldOwner,rpc,reinterpret_cast<const uint8_t *>(oldReply),12);
    assert(rpc->context==replacement && d.state==Transport::Lost && !d.rpc.reverse);
    puts("PASS obsolete binding cannot clear new channel owner or consume a reply");
    setup();connect();now+=3001;tick();assert(d.state==Transport::Lost && d.amdb.result==ETIMEDOUT);
    setup();connect();unsigned close[]={3|(5u<<16),0};push(close,8);assert(qcom_glink_poll(&link)==1);
    tick(); assert(d.state==Transport::Lost && !rpc->context && !gpr->context);
    setup();tick();response(d.rpc.call.wire.ctx,77);tick();assert(d.rpc.failure==77 && !gpr->context);
    setup();tick();now+=2501;complete();assert(d.state==Transport::Lost && d.rpc.failure==ETIMEDOUT);
    puts("PASS revocation, stale SSR reply, altered descriptor, null handle, deadlines, close and DSP error");
    d.reset();
    assert(!d.prepare(link,timeMs,[](const char *name,uint8_t *p,unsigned n){
        const int rc=library(name,p,n); p[n-1]^=1; return rc;
    }));
    assert(d.state==Transport::FileError && !d.libraries.valid);
    puts("PASS module mismatch blocked before any channel takeover");
}
