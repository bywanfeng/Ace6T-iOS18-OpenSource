// SPDX-License-Identifier: BSD-2-Clause-Patent
#if defined(KERNEL) || defined(NDEBUG)
#error Host fixtures only
#endif
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "PlrPlayback.hpp"


using namespace plraudio;
extern "C" int writeMix(Ace6tAudioControl *, Ace6tAudioRing *, float *, unsigned);

namespace plraudio {
using IOReturn=int;
enum {kIOReturnSuccess,kIOReturnNotReady,kIOReturnExclusiveAccess};
struct IOUserClient {} user;
Ace6tAudioControl storage{}, *control=&storage;
Ace6tAudioRing output{}, *ring=&output;
Output plrOutput;
IOUserClient *outputOwner;
bool held,*controlLock=&held;
void IOLockLock(bool *lock) { assert(!*lock); *lock=true; }
void IOLockUnlock(bool *lock) { assert(*lock); *lock=false; }
uint64_t mach_absolute_time() { return 10; }
#include "service.inc"
unsigned publications;
extern "C" bool ace6t_audio_publish(uint32_t mode) {
    assert(mode==Ace6tAudioLive && !outputOwner && !control->state);
    control->state=Ace6tAudioReady;
    ++publications;
    return request(&user,true)==kIOReturnSuccess;
}
}
static void read(const std::string &name,uint8_t *out,unsigned bytes) {
    FILE *f=fopen(name.c_str(),"rb");
    assert(f && fread(out,1,bytes,f)==bytes && fgetc(f)==EOF && !fclose(f));
}
static uint8_t profile[608];
static Program input{};
static uint32_t word(const uint8_t *x) {
    uint32_t v;
    memcpy(&v,x,sizeof(v));
    return v;
}
using Bytes=std::vector<uint8_t>;
constexpr uint64_t epoch=150;
constexpr uint32_t handle=9;
constexpr unsigned re[]={6132,6197};

struct Rig {
    Playback play{};
    Program p=input;
    QcomGlink ap{},dsp{};
    QcomGlinkChannel *a,*d;
    uint32_t h1=0,t1=0,h2=0,t2=0;
    uint8_t f1[16384]{},f2[16384]{},apRx[4*512]{},dspRx[4*4096]{};
    alignas(4096) uint8_t pcm[3*4096]{};
    PlaybackBoard owner{};
    uint64_t now=100;
    calibration::Snapshot snapshot{};
    bool canRead=true;
    SpeakerFeedback fb{};
    unsigned damage=0,stallVi=0;
    bool missingFeedback=false;
    unsigned sampleMs=0,pauseMs=0,stuck=0,offReads=0;
    unsigned cleans=0,on=0,off=0,trips=0,reset=0,calls=0;
    bool accepted=false,authorized=true,vi=true,failRight=false,failOff=false,dirty=false;
    std::vector<Bytes> packets;
    static Rig &self(void *ctx) {return *static_cast<Rig *>(ctx);}
    static void collect(void *ctx,QcomGlinkChannel *,const uint8_t *data,unsigned n) {
        self(ctx).packets.emplace_back(data,data+n);
    }
    static void answer(void *ctx,QcomGlinkChannel *,const uint8_t *data,unsigned n) {
        auto &r=self(ctx);
        ++r.calls;
        r.accepted=r.play.receive(r.p,epoch,r.now,data,n);
    }
    void loop() {
        for(unsigned i=0;i<8;++i) {
            assert(qcom_glink_poll(&dsp)>=0);
            assert(qcom_glink_poll(&ap)>=0);
        }
    }
    Rig() {
        assert(!control->state && !outputOwner);
        publications=0;
        qcom_glink_init(&ap,{&h1,&t1,f1,sizeof(f1)},{&h2,&t2,f2,sizeof(f2)},nullptr,nullptr);
        qcom_glink_init(&dsp,{&h2,&t2,f2,sizeof(f2)},{&h1,&t1,f1,sizeof(f1)},nullptr,nullptr);
        QcomGlinkClient client{nullptr,answer},server{nullptr,collect};
        a=qcom_glink_channel(&ap,"adsp_apps",512,4,apRx,&client,this,1);
        d=qcom_glink_channel(&dsp,"adsp_apps",4096,4,dspRx,&server,this,0);
        loop();assert(a && d && a->up && d->up);
        play.reset();
        assert(!play.install(profile,607) && play.install(profile,608));
        assert(play.progress(p,ap,a,epoch,now,true) && packets.empty() && !publications);
        auto &b=owner;
        b.ctx=this;
        b.lease={PLR_AUDIO_TAG,epoch,34,0xbc000000,0xbd001000,PlrAudioPdBytes,PlrAudioPoolBytes,3,3,31,0};
        b.lease.crc=plrAudioCrc(&b.lease);
        b.physical=plrAudioRpcBase(&b.lease)+PlrAudioPcmOffset;
        b.device=0x118000000ULL;
        b.pcm=pcm; b.pcmBytes=sizeof(pcm);
        const calibration::Layout layout{{{0x35,1},{0x34,0}},11,42,epoch,0,1,401,1107};
        assert(calibration::decode(layout,{"      6132      6197",20,11,42},{"       763",10,11,42},
                               b.calibration));
        assert(b.calibration.channel[0].milliOhm==re[0] && b.calibration.channel[1].milliOhm==re[1]);
        b.sourceId=layout.source; b.snapshotId=layout.snapshot;
        snapshot.layout=layout;
        snapshot.leaseKey=b.lease.key;
        memcpy(snapshot.re,"      6132      6197",20); snapshot.reBytes=20;
        memcpy(snapshot.f0,"       763",10); snapshot.f0Bytes=10;
        b.records=[](void *v,const PlrAudioLease &l,calibration::Snapshot &out){
            auto &r=self(v);
            if (!r.canRead || l.key!=r.owner.lease.key || l.epoch!=epoch) return false;
            out=r.snapshot;
            return true;
        };
        b.mapped=[](void *v,uint64_t e,uint64_t key,uint64_t pa,uint64_t iova,const void *cpu,unsigned n){
            auto &r=self(v);
            return e==epoch && key==34 && pa==r.owner.physical && iova==r.owner.device && cpu==r.pcm &&
                   n==sizeof(r.pcm) && r.authorized;
        };
        b.clean=[](void *v,uint64_t e,const void *at,unsigned n){
            auto &r=self(v);
            assert(n==2880 && e==epoch && at==r.pcm+4096*(r.cleans%3));
            ++r.cleans;
            return !r.dirty;
        };
        b.feedback=[](void *v,uint64_t e,SpeakerFeedback &out){
            auto &r=self(v);
            if (r.missingFeedback || e!=epoch) return false;
            r.fb.session=e;
            const uint8_t cmd[4]={0,128,141,0};
            uint8_t reply[8]={};
            reply[2]=static_cast<uint8_t>(r.damage);
            r.fb.ingest(e,r.fb.sequence+1,cmd,4,0,reply,8);
            for(unsigned i=0;i<2;++i) {
                if (!(r.stallVi&(1u<<i))) ++r.fb.frames[i];
                r.fb.frameTime[i]=r.now;
            }
            out=r.fb;
            return true;
        };
        b.clockMs=[](void *v){ return self(v).now; };
        b.preEnable[0]=b.preEnable[1]=6; // synthetic only
        b.sample=[](void *v,uint64_t e,unsigned idx,SpeakerHealth &s){
            auto &r=self(v);
            if (!r.off) r.now+=r.sampleMs;
            s={e,r.now,r.now,0x34+idx,0x9866,0,14,0x81,6,0,r.vi,true,true};
            if (r.off) {
                assert(r.off==3);
                ++r.offReads;
                if (!(r.stuck&(1u<<idx))) {s.control=1;s.flags1=0;s.manager=0;return true;}
            }
            if (r.on&(1u<<idx)) { s.control=8;s.flags1|=0x600;s.manager=9; }
            if (idx && !r.off) r.now+=r.pauseMs;
            return e==epoch && idx<2;
        };
        b.enable=[](void *v,uint64_t e,unsigned addr){
            auto &r=self(v);
            assert(e==epoch && r.p.viRunning && r.cleans && publications);
            if (r.failRight && addr==0x35) return false;
            r.on|=1u<<(addr-0x34);
            return true;
        };
        b.powerDown=[](void *v,uint64_t e,unsigned addr){
            auto &r=self(v);
            assert(e==epoch && addr>=0x34 && addr<=0x35);
            r.off|=1u<<(addr-0x34);
            return !(addr==0x34 && r.failOff);
        };
        b.resetPair=[](void *v,uint64_t e){ ++self(v).reset; return e==epoch; };
        b.quarantine=[](void *v,uint64_t e){ assert(e==epoch); ++self(v).trips; };
    }
    ~Rig() { play.stop(); assert(!outputOwner && !control->state && !held); }
    void bind() {
        assert(play.bind(epoch,owner,PlaybackHal::kernel()));
        assert(!play.bind(epoch,owner,PlaybackHal::kernel()));
        assert(play.progress(p,ap,a,epoch,now,false) && !publications);
    }
    bool step() {
        ++now;
        auto ok=play.progress(p,ap,a,epoch,now,true);
        loop();
        return ok;
    }
    GprPacket parsed(unsigned i) {
        GprPacket q{};
        assert(i<packets.size() && !gpr_decode(packets[i].data(),packets[i].size(),&q));
        return q;
    }
    bool reply(unsigned index,unsigned error=0,unsigned corrupt=0,bool delivered=true) {
        GprPacket q=parsed(index),r{};
        r.src_port=q.dst_port;r.dst_port=q.src_port;
        r.src_domain=q.dst_domain;r.dst_domain=q.src_domain;r.token=q.token;
        r.opcode=GPR_OP_BASIC_RESULT;
        uint32_t words[8]={q.opcode,error};
        unsigned bytes=8;
        if (q.opcode==Playback::kMap) {
            assert(q.payload_bytes==20 && word(q.payload+16)==3*4096 && word(q.payload+12)==1);
            r.opcode=Playback::kMapped; words[0]=error?0:handle; bytes=4;
        } else if(q.opcode==Playback::kOn || q.opcode==Playback::kOff) {
            r.opcode=q.opcode==Playback::kOn?Playback::kRequested:Playback::kReleased;
            if (q.opcode==Playback::kOn) assert(word(q.payload+40)==3072000);
        } else if(q.opcode==Playback::kWrite && corrupt!=7) {
            assert(q.payload_bytes==44 && word(q.payload+8)==handle && word(q.payload+12)==2880);
            r.opcode=Playback::kDone;
            words[0]=word(q.payload);words[1]=0;words[2]=handle;words[3]=error;bytes=32;
            if (corrupt==1) words[0]^=4096;
            if (corrupt==2) ++words[2];
            if (corrupt==3) bytes=16;
            if (corrupt==4) ++words[7];
        }
        if (corrupt==5) ++r.src_port;
        if (corrupt==6) r.token^=0x100;
        uint8_t wire[96];
        auto n=gpr_encode(wire,sizeof(wire),&r,words,bytes);
        assert(n && !play.receive(p,epoch-1,now,wire,n));
        unsigned before=calls;
        assert(!qcom_glink_send(&dsp,d,wire,n));
        loop();
        if (!delivered) { assert(calls==before); return false; }
        assert(calls==before+1);
        return accepted;
    }
    void start() {
        bind();
        for (unsigned i=0;i<23;++i) {
            assert(step() && packets.size()==i+1 && !publications && !on);
            assert(!reply(i,0,5) && !reply(i,0,6));
            assert(reply(i) && !reply(i));
        }
        assert(p.viRunning && play.phase==Playback::Monitor && !publications);
        assert(step() && publications==1 && !on);
    }
    void produce(unsigned periods) {
        float audio[960];
        for (unsigned i=0;i<480;++i){ audio[2*i]=0.5f;audio[2*i+1]=-0.5f; }
        while(periods--) {
            assert(!writeMix(control,ring,audio,128));
            assert(!writeMix(control,ring,audio,352));
        }
    }
};

void normal() {
    Rig r;
    r.start();
    r.produce(2);assert(r.step() && !r.cleans && !r.on);
    r.produce(1);
    // Occupy all four peer intents with actual sends. No manual editing of
    // credits or RX_DONE. The peer only polls after we attempt the first PCM.
    Bytes filler(4072,0xa5);
    for(unsigned i=0;i<4;++i) assert(!qcom_glink_send(&r.ap,r.a,filler.data(),4072));
    assert(r.step() && r.cleans==1 && r.packets.size()==27 && !r.on);
    for(unsigned i=23;i<27;++i) assert(r.packets[i]==filler);
    r.packets.resize(23);
    assert(r.step() && r.cleans==3 && r.packets.size()==26 && r.on==3);
    for (unsigned i=0;i<3;++i) {
        assert(word(r.parsed(23+i).payload)==4096*i);
        const uint8_t pair[]={0,0xff,0x3f,0,1,0xc0};
        for(unsigned j=0;j<480;++j) assert(!memcmp(r.pcm+4096*i+j*6,pair,sizeof(pair)));
    }
    assert(!r.reply(23,0,7) && r.reply(25) && !r.reply(25));
    assert(r.step() && !control->out_frames);
    assert(r.reply(23) && r.step() && control->out_frames==480);
    assert(r.reply(24) && r.step() && control->out_frames==1440);
    r.produce(1);assert(r.step() && r.packets.size()==27 && r.cleans==4);
    assert(r.reply(26) && r.step() && control->out_frames==1920);
    assert(!r.play.drain(epoch-1) && r.play.drain(epoch) && r.off==3 && !control->state);
    unsigned i=27;
    for (auto op:{Playback::kStop,Playback::kClose,Playback::kStop,Playback::kClose,Playback::kUnmap,Playback::kOff}) {
        assert(r.step() && r.parsed(i).opcode==op && r.reply(i));++i;
    }
    assert(!r.trips && r.play.phase==Playback::Closed && !r.p.viRunning && r.play.completed==4);
    puts("PASS real C11 profile, 2-way GLINK, MAP/PRM + 21 graph commands, HAL WriteMix -> 3 PCM slots, out-of-order V2 replies, drain");
}
void faults() {
    for (unsigned i=0;i<23;++i) {
        Rig r;r.bind();
        for(unsigned j=0;j<i;++j) assert(r.step() && r.reply(j));
        assert(r.step() && !r.reply(i,1) && !publications && !r.on && r.trips==1 && r.off==3);
        assert(!r.step() && !r.reply(i) && r.trips==1);
    }
    for (unsigned i=0;i<14;++i) {
        Rig r;r.start();r.produce(3);
        if (i==0) r.vi=false;
        if (i==1) r.failRight=r.failOff=true;
        if (i==2) r.dirty=true;
        if (i==3) r.authorized=false;
        if (i==4) ++r.a->rcid;
        if (i==5) r.ap.broken=1;
        if (i==6) r.a->remote[1].id=r.a->remote[0].id;
        if(i<=6) {
            assert(!r.play.progress(r.p,r.ap,r.a,epoch,++r.now,true));
        } else {
            assert(r.step() && r.packets.size()==26);
            if (i<=10) assert(!r.reply(23,0,i-6));
            if (i==11) assert(!r.reply(23,1));
            if (i==12) {r.now+=81;assert(!r.reply(23));}
            if (i==13) {
                assert(!request(&user,false) && !request(&user,true));
                assert(r.reply(23) && !r.step());
            }
        }
        r.play.stop();
        assert(!control->out_frames && !control->state && r.trips==1 && r.off==3 &&
               r.play.phase==Playback::Failed && (r.reset==1)==(i==1));
    }
    puts("PASS every MAP/PRM/graph error, dual powerdown, failed readback -> reset, VI/DMA/GLINK loss, malformed V2, timeout and HAL restart");
}
void protection() {
    unsigned reads=0, refusals=0;
    for (unsigned i=0;i<2;++i) for (bool on:{false,true}) {
        const uint8_t regs[]={0,0x10,0x11,0x12,0x13,3};
        const uint16_t values[]={uint16_t(on?8:0),14,uint16_t(on?0x681:0x81),uint16_t(on?9:6),0,0x9866};
        SpeakerHealth s{};
        s.session=epoch;s.stamp=s.viStamp=100;
        s.viActive=s.withinThermalLimit=s.watchdogArmed=true;
        for (unsigned n=0;n<=6;++n) {
            unsigned j=0;
            s.revision=0x9866;
            bool ok=s.readRegisters(i,[&](unsigned address,unsigned reg,uint16_t &value) {
                assert(j<6 && reg==regs[j] && address==0x34+i);
                ++reads;
                if(j==n) return false;
                value=values[j++];
                return true;
            });
            assert(ok==(n==6) && s.good(epoch,100,i,on,6)==ok);
        }
        assert(s.good(epoch,110,i,on,6) && !s.good(epoch,111,i,on,6) && !s.good(epoch,99,i,on,6));
        assert(!s.good(epoch-1,100,i,on,6) && !s.good(epoch,100,i^1,on,6) && !s.good(epoch,100,i,!on,6));
        for (unsigned n=0;n<7;++n) {
            auto h=s;
            if (n==0) h.viActive=false;
            if (n==1) h.withinThermalLimit=false;
            if (n==2) h.watchdogArmed=false;
            if (n==3) h.viStamp=89;
            if (n==4) h.viStamp=101;
            if (n==5) h.revision=0x9865;
            if (n==6) h.manager|=0x2000;
            assert(!h.good(epoch,100,i,on,6));++refusals;
        }
        const unsigned masks[]={0xc0b,0x807e,0x1787,3};
        for (unsigned n=0;n<4;++n) for(unsigned k=1;k<=0x8000;k<<=1) if (masks[n]&k) {
            auto h=s;
            uint16_t *fields[]={&h.control,&h.flags0,&h.flags1,&h.flags3};
            *fields[n]^=k;
            assert(!h.good(epoch,100,i,on,6));++refusals;
        }
    }
    for (unsigned fault=0;fault<4;++fault) {
        Rig r;r.start();r.produce(3);
        assert(r.step() && r.on==3);
        if (!fault) r.vi=false;
        if (fault==1) r.authorized=false;
        if (fault==2) --r.a->rcid;
        if (fault==3) r.now+=81;
        assert(!r.step() && r.off==3 && r.trips==1 && !control->state);
        assert(!r.reply(23,0,0,fault!=2) && !r.play.completed && !control->out_frames);
    }
    printf("PASS %u read callbacks, %u bad status/telemetry rejections and 4 post-enable faults\n",reads,refusals);
}
void calibrationFiles() {
    Rig r;
    const calibration::Layout valid{{{0x34,0},{0x35,1}},11,42,epoch,0,1,401,1107};
    const calibration::Slice a{"      6132      6197",20,11,42},b{"       763",10,11,42};
    auto result=r.owner.calibration;
    assert(calibration::decode(valid,a,b,result));
    unsigned rejected=0;
    auto reject=[&](calibration::Layout d,calibration::Slice reFile,calibration::Slice f0File) {
        result=r.owner.calibration;
        assert(!calibration::decode(d,reFile,f0File,result));
        assert(!result.valid(epoch) && !result.hertz && !result.channel[0].session &&
               !result.channel[1].milliOhm);
        ++rejected;
    };
    for(unsigned i=0;i<20;++i) reject(valid,{a.bytes,i,11,42},b);
    for(unsigned i=0;i<10;++i) reject(valid,a,{b.bytes,i,11,42});
    reject(valid,{nullptr,20,11,42},b);
    reject(valid,{a.bytes,21,11,42},b);
    reject(valid,a,{"       763       764",20,11,42});
    reject(valid,{a.bytes,20,12,42},b);
    reject(valid,a,{b.bytes,10,11,43});
    for(unsigned i=0;i<12;++i) {
        auto d=valid;
        if (i==0) d.session=0;
        if (i==1) d.channels[0].address=0x35;
        if (i==2) d.channels[1]=d.channels[0];
        if (i==3) d.channels[1].index=2;
        if (i==4) d.channels[1].index=UINT32_MAX;
        if (i==5) d.f0Count=2;
        if (i==6) d.instance=1;
        if (i==7) d.lowHz=763;
        if (i==8) d.highHz=763;
        if (i==9) d.source=0;
        if (i==10) d.snapshot=0;
        if (i==11) d.channels[0].index=1;
        reject(d,a,b);
    }
    for(const char *bad:{"          ","         0","      5100","      7300","     +6100",
                         "     -6100","     06100","9999999999","4294973428","     61 00"}) {
        std::string reFile(a.bytes,a.length);
        for (unsigned i=0;i<2;++i) {
            reFile.replace(10*i,10,bad,10);
            reject(valid,{reFile.data(),reFile.size(),11,42},b);
            reFile.replace(10*i,10,a.bytes+10*i,10);
        }
    }
    for (unsigned i=0;i<30;++i) for(char ch:{'\t','\n','\0','+','-',',','x'}) {
        std::string field(i<20?a.bytes:b.bytes);
        field[i<20?i:i-20]=ch;
        const calibration::Slice bad{field.data(),field.size(),11,42};
        reject(valid,i<20?bad:a,i<20?b:bad);
    }
    printf("PASS C11 synthetic fixed-width Re25 and F0, %u invalid records rejected with empty output\n",rejected);
}
void calibrationLimits() {
    Rig r;
    for (unsigned f:{0u,400u,401u,402u,1106u,1107u,1108u,UINT32_MAX}) {
        auto c=r.owner.calibration;
        c.hertz=f;
        assert(c.valid(epoch)==(f>401 && f<1107));
    }
    for (unsigned i=0;i<5;++i) {
        auto c=r.owner.calibration;
        if (i==0) c.minHertz=0;
        if (i==1) c.maxHertz=0;
        if (i==2) c.maxHertz=UINT32_MAX;
        if (i==3) c.f0Count=0;
        if (i==4) c.f0Count=2;
        assert(!c.valid(epoch));
    }
    for (unsigned i=0;i<2;++i) for (unsigned n:{0u,5099u,5100u,5101u,7299u,7300u,7301u,UINT32_MAX}) {
        auto c=r.owner.calibration;
        c.channel[i].milliOhm=n;
        assert(c.valid(epoch)==(n>5100 && n<7300));
        if (n<=5100 || n>=7300) {
            auto before=input;
            assert(!c.apply(before,epoch) && !memcmp(&input,&before,sizeof(input)));
        }
    }
    puts("PASS C11 open-interval Re25 on both devices, F0 limits, missing ranges and unsupported multi-F0");
}
void guard() {
    Rig r;
    for(unsigned i=0;i<10;++i) {
        auto b=r.owner;
        if(i==0) ++b.lease.key;
        if(i==1) b.calibration.channel[1].milliOhm=7400;
        if(i==2) b.calibration.channel[0].milliOhm=5099;
        if(i==3) b.calibration.channel[1].address=0x34;
        if(i==4) --b.calibration.channel[1].session;
        if(i==5) b.calibration.hertz=0;
        if(i==6) ++b.physical;
        if(i==7) ++b.device;
        if(i==8) b.pcmBytes+=4096;
        if(i==9) b.resetPair=nullptr;
        assert(!r.play.bind(epoch,b,PlaybackHal::kernel()));
    }
    assert(!r.on && !r.off && !r.trips && !publications && r.packets.empty());
    const auto &c=r.owner.calibration;
    auto q=input;
    assert(c.apply(q,epoch));
    unsigned changed=0;
    for(unsigned i=0;i<q.used;++i) changed+=q.storage[i]!=input.storage[i];
    assert(changed>=10);
    const uint8_t pattern[]={0,0x81,5,6,0x21,0xca,6,0x32,0x6e};
    unsigned found=0;
    for(unsigned j=0;j+sizeof(pattern)<=q.used;++j)
        if (!memcmp(pattern,q.storage+j,sizeof(pattern))) ++found;
    assert(found==2);
    puts("PASS rejected stale and mismatched credentials, replaced both stock and reference Re25 fields");
}
void boundary() {
    for (unsigned n=0;n<10;++n) {
        Rig r;
        auto b=r.owner;
        assert(b.valid(epoch));
        if (!n) b.records=nullptr;
        if (n==1) ++b.sourceId;
        if (n==2) ++b.snapshotId;
        if (n==3) ++r.snapshot.leaseKey;
        if (n==4) ++r.snapshot.layout.session;
        if (n==5) --r.snapshot.reBytes;
        if (n==6) ++r.snapshot.f0Bytes;
        if (n==7) ++b.calibration.hertz;
        if (n==8) ++b.calibration.channel[1].milliOhm;
        if (n==9) r.canRead=false;
        assert(!b.valid(epoch));
    }
    for (unsigned n=0;n<3;++n) {
        Rig r; r.start(); r.produce(3);
        assert(r.step() && r.on==3);
        if(n==0) ++r.snapshot.layout.snapshot;
        if(n==1) r.snapshot.re[9]='1';
        if(n==2) r.canRead=false;
        assert(!r.step() && r.off==3 && r.trips==1);
    }
    puts("PASS pinned calibration required before binding and during playback, changed in-range values rejected");

    const uint8_t cmd[4]={0,128,141,0};
    uint8_t reply[9]={};
    for(unsigned v=0;v<256;++v) {
        SpeakerFeedback f{};
        f.session=epoch;
        reply[2]=static_cast<uint8_t>(v);
        assert(f.ingest(epoch,1,cmd,4,0,reply,8)==!(v&6u));
        reply[2]=0;
        assert(f.ingest(epoch,2,cmd,4,0,reply,8)==!(v&6u));
        assert(f.faults==((v>>1)&3));
        assert(!f.ingest(epoch-1,3,cmd,4,0,reply,8) && !f.invalid);
        assert(!f.ingest(epoch,2,cmd,4,0,reply,8) && f.invalid);
    }
    for(unsigned n=0;n<=13;++n) {
        if (n==8) continue;
        SpeakerFeedback f{}; f.session=epoch;
        assert(!f.ingest(epoch,n==10?2:1,cmd,n==11?3:4,n==12?-1:0,n==13?nullptr:reply,n<=9?n:8));
        assert(f.invalid && !f.ingest(epoch,1,cmd,4,0,reply,8));
    }
    for(unsigned n=0;n<7;++n) {
        Rig r; r.start(); r.produce(3);
        if (n) assert(r.step() && r.on==3);
        if (n<4) r.damage=n?n*2:6;
        else if (n<6) r.stallVi=(1u<<(n-4));
        else r.missingFeedback=true;
        assert(!r.step() && r.off==3 && r.trips==1);
        if(!n) assert(!r.on);
    }
    puts("PASS 256 PAL status bytes, sticky stereo damage, malformed or missing results, frozen VI per channel");
    SpeakerHealth h={epoch,100,100,0x34,0x9866,0,14,0x81,6,0,true,true,true};
    for (unsigned k : {0u,8u,16u}) {
        Rig r;
        for (unsigned i=0;i<2;++i) {
            auto b=r.owner; b.preEnable[i]=k;
            assert(!b.valid(epoch));
        }
    }
    unsigned managers=0;
    for (unsigned i=0;i<16;++i) {h.manager=i;managers+=h.good(epoch,100,0,false,6);}
    h.manager=6;
    h.flags0|=1;
    bool por=h.good(epoch,100,0,false,6);
    h.flags0&=~1;
    bool ok=h.readRegisters(0,[](uint8_t,uint8_t reg,uint16_t &out){if(reg==3) {out=0x9866;return false;}return true;});
    bool leaked=h.good(epoch,100,0,false,6);
    printf("preflight accepted_states=%u POR=%d valid_after_failed_ID=%d\n",managers,por,leaked);
    assert(!ok && managers==1 && !por && !leaked);
    for (unsigned mask=0;mask<4;++mask) {
        Rig r; r.start(); r.produce(3); assert(r.step() && r.on==3); r.stuck=mask;
        bool drained=r.play.drain(epoch);
        printf("stuck=%u drain=%d reads=%u confirmed=%u reset=%u quarantine=%u\n",mask,drained,r.offReads,r.play.offMask,r.reset,r.trips);
        assert(drained==(!mask) && r.off==3 && r.offReads==2u);
        assert(r.play.offMask==(3u^mask) && r.reset==(mask!=0) && r.trips==(mask!=0));
    }
    for (unsigned x=0;x<4;++x) {
        Rig r; r.start(); r.produce(3); assert(r.step() && r.on==3);
        if(x==0) r.sampleMs=1;
        if(x==1) r.pauseMs=11;
        if(x==2) r.now+=9;
        if(x==3) r.now+=10;
        const auto start=r.now;
        bool live=r.step();
        printf("time_case=%u elapsed_ms=%llu live=%d\n",x,(unsigned long long)(r.now-start),live);
        assert(live==(x==0||x==2));
        if (!live) assert(r.off==3 && r.trips==1);
    }
}

int main(int argc,char **argv) {
    assert(argc==3);
    read(argv[2],profile,sizeof(profile));
    input.reset();
    route::Plan plan{};
    assert(!plan.build(4096,[&](const route::File &f,uint8_t *out){
        read(std::string(argv[1])+"/"+f.name,out,f.bytes);return 0;
    },[](const uint8_t *p,unsigned n){return input.record(p,n);}));
    assert(input.seal(plan.packets,plan.records));
    calibrationFiles();calibrationLimits();guard();normal();faults();protection();boundary();
}
