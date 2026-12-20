// SPDX-License-Identifier: BSD-2-Clause-Patent
#if defined(KERNEL) || defined(NDEBUG)
#error Host test only
#endif
#include <cassert>
#include <cstring>
#include <cstdio>
#include <string>
#include "PlrAudioControl.hpp"
using namespace plraudio;
// Exercise the kernel side of the reservation with synthetic DT and VM
// inputs. Do not dereference any physical address.
using DTEntry=const char *;
static constexpr int kSuccess=0;
static PlrAudioLease lease{};
static uint64_t heapPair[2];
static unsigned inUse,probes;
static int SecureDTLookupEntry(void *,const char *path,DTEntry *node) {
    *node=path;
    return strcmp(path,"/chosen") && strcmp(path,"/chosen/memory-map");
}
static int SecureDTGetProperty(DTEntry node,const char *name,const void **p,unsigned *n) {
    if (!strcmp(node,"/chosen") && !strcmp(name,PLR_AUDIO_PROPERTY)) {
        *p=&lease; *n=sizeof(lease); return kSuccess;
    }
    if (!strcmp(node,"/chosen/memory-map") && !strcmp(name,"AudioPdHeap")) {
        *p=heapPair; *n=sizeof(heapPair); return kSuccess;
    }
    return 1;
}
static void IOLog(const char *fmt,...) {
    assert(!strncmp(fmt,"PLR areserve ",13) || !strncmp(fmt,"PLR aintent ",12));
}
#include "PlrAudioRuntime.hpp"
extern "C" boolean_t pmap_valid_page(ppnum_t page) {
    ++probes;
    return page==inUse;
}
static void consumer(const Program &staged) {
    uint64_t starts[40],sizes[40];
    for (unsigned i=0;i<40;++i) {
        starts[i]=0x100000000ULL+0x100000*i;
        sizes[i]=0x100000;
    }
    for (unsigned i=0;i<6;++i) {
        lease={PLR_AUDIO_TAG,12,34,0xbc000000,0xbd001000,PlrAudioPdBytes,PlrAudioPoolBytes,3,3,31,0};
        lease.crc=plrAudioCrc(&lease);
        heapPair[0]=lease.heap;
        heapPair[1]=lease.heapBytes;
        inUse=probes=0;
        if (i==1) inUse=(lease.pool+lease.poolBytes-4096)>>PAGE_SHIFT;
        if (i==2) ++heapPair[0];
        if (i==3) lease.flags=0;
        if (i==4) starts[39]=lease.pool;
        plr_audio_boot(12,34,0x200000000ULL,0x100000,0x84000000,0x85000000,starts,sizes,40);
        starts[39]=0x100000000ULL+0x100000*39;
        assert(bool(reserved)==(i==0 || i==5));
        // PAGE_SHIFT=14 so four EFI pages share this final VM page.
        assert(probes==(i==1?768+208:i>1 && i<5?0:768+211));
        QcomGlink g{};
        uint32_t rh=0,rt=0,th=0,tt=0;
        uint8_t rx[256]{},tx[256]{};
        unsigned kicks=0;
        qcom_glink_init(&g,{&th,&tt,tx,256},{&rh,&rt,rx,256},[](void *p){++*static_cast<unsigned*>(p);},&kicks);
        g.version_sent=g.version_agreed=1;
        QcomGlinkClient cb{};
        auto *c=qcom_glink_channel(&g,"fastrpcglink-apps-dsp",0,0,nullptr,&cb,nullptr,0);
        assert(c);
        c->open_sent=c->open_acked=c->remote_open=c->up=1;
        c->rcid=5;
        program=staged;
        assert(program.phase==Program::Building);
        intent={};
        progress(g,3952,17,133,100,false);
        progress(g,3952,17,133,101,false);
        assert(program.phase==Program::Staged && g.tx_messages==reserved && th==reserved*8);
        assert(intent.phase==(reserved?Intent::Waiting:Intent::Idle));
        progress(g,3952,17,133,102,true);
        assert(program.phase==Program::Failed && intent.phase==Intent::Lost && !c->context);
    }
    puts("PASS ADT consumer and live progress hook on RAM inputs, 979 probes, stale/rejected lease, link loss");
}

static void check(unsigned scenario) {
    uint8_t rx[256]{}, tx[256]{};
    uint32_t rh=0,rt=0,th=0,tt=0;
    QcomGlink g{};
    unsigned kicks=0;
    qcom_glink_init(&g,{&th,&tt,tx,256},{&rh,&rt,rx,256},[](void *p){++*static_cast<unsigned*>(p);},&kicks);
    g.version_sent=g.version_agreed=1;
    QcomGlinkClient cb{};
    auto c=qcom_glink_channel(&g,"fastrpcglink-apps-dsp",0,0,nullptr,&cb,nullptr,0);
    assert(c);
    c->open_sent=c->open_acked=c->remote_open=c->up=1;
    c->rcid=5;
    for (int i=0;i<=10003;i+=5) {
        route::Credits observed{};
        observed.sample(g);
        assert(!observed.rpc && !th);
    }
    auto feed=[&](std::initializer_list<unsigned> packet) {
        memcpy(rx+rh,packet.begin(),packet.size()*4); rh+=packet.size()*4;
        assert(qcom_glink_poll(&g)>0);
    };
    Intent r{};
    auto poll=[&](unsigned ms){ r.poll(g,ms,plr_audio_request_intent); };
    if (scenario==1) c->remote[0]={7,40,1,0};
    if (scenario==2) th=248;
    if (scenario==3) c->remote[0]={8,40,1,1};
    if (scenario==4) c->remote[0]={9,39,1,0};
    r.begin(g,0);
    poll(0);
    if (scenario==1) {assert(!kicks && r.phase==Intent::Available && !r.sent); return;}
    if (scenario==2) {assert(!kicks && r.phase==Intent::Fifo); tt=248;poll(5);}
    assert(kicks==1 && r.phase==Intent::Waiting && r.sent==1);
    uint32_t cmd[2];
    memcpy(cmd,tx+tt,sizeof(cmd));
    assert(cmd[0]==(7u | (unsigned(c->lcid)<<16)) && cmd[1]==40 && g.tx_messages==1);
    feed({8|(5<<16),scenario==5?0u:1u});
    poll(10);
    if (scenario==5) {assert(r.phase==Intent::Denied); return;}
    assert(r.phase==Intent::Waiting);
    if (scenario==6) poll(2001);
    feed({5|(5<<16),1,40,9});
    poll(2001u-(scenario!=6));
    if (scenario==6) {assert(r.phase==Intent::Expired); return;}
    if (scenario==4) {assert(r.phase==Intent::Invalid); return;}
    assert(r.phase==Intent::Available && !c->remote[1].busy && g.tx_messages==1);
    feed({3|(5<<16),0});
    poll(2001);
    assert(r.phase==Intent::Lost);
    r.close();
}

static void read(const std::string &path, uint8_t *out,unsigned bytes) {
    FILE *f=fopen(path.c_str(),"rb");
    assert(f && fread(out,1,bytes,f)==bytes && fgetc(f)==EOF && !fclose(f));
}
int main(int argc,char **argv) {
    assert(argc==3);
    for (unsigned i=0;i<7;++i) check(i);
    puts("PASS real GLINK FIFO, passive vs 8-byte request, backpressure, denial, duplicate, delayed credit and close");
    uint8_t profile[608];
    read(argv[2],profile,sizeof(profile));
    assert(tfaProfile(profile,sizeof(profile)));
    for (unsigned i=0;i<sizeof(profile);++i) {
        profile[i]^=1; assert(!tfaProfile(profile,sizeof(profile))); profile[i]^=1;
    }
    Program staged{};
    staged.reset();
    route::Plan plan{};
    assert(!plan.build(4096,[&](const route::File &f,uint8_t *out){
        read(std::string(argv[1])+"/"+f.name,out,f.bytes);return 0;
    },[&](const uint8_t *p,unsigned n){return staged.record(p,n);}));
    consumer(staged);
    assert(staged.seal(plan.packets,plan.records) && staged.count==21 && staged.viCount==6);
    for (unsigned mode=0;mode<3;++mode) {
        Program p=staged;
        assert(!p.start(0,1) && p.start(42,10) && !p.commit(42,10,0));
        for (unsigned i=0;i<21;++i) {
            unsigned n;
            const auto *wire=p.packet(42,n);
            GprPacket q{};
            assert(wire && !gpr_decode(wire,n,&q) && q.token==10+i);
            if (i==4 || i==19) assert(q.opcode==Program::kPrepare);
            if (i==5 || i==20) assert(q.opcode==Program::kStart);
            assert(!p.commit(41,q.token,1) && p.commit(42,q.token,1));
            GprPacket response{};
            response.src_port=q.dst_port; response.dst_port=q.src_port;
            response.src_domain=q.dst_domain; response.dst_domain=q.src_domain;
            response.token=q.token;response.opcode=GPR_OP_BASIC_RESULT;
            uint32_t payload[]={q.opcode,unsigned(mode==2 && i==5)};
            uint8_t reply[32];
            assert(gpr_encode(reply,sizeof(reply),&response,payload,8)==32);
            assert(!p.reply(41,20,reply,32) && !p.reply(42,20,reply,31));
            reply[16]^=1;assert(!p.reply(42,20,reply,32));reply[16]^=1;
            if (mode && i==5) {
                assert(!p.reply(42,mode==1?2002:2001,reply,32));
                assert(!p.viRunning && !p.packet(42,n));break;
            }
            assert(p.reply(42,2001,reply,32) && !p.reply(42,2001,reply,32));
        }
        assert(p.phase==(mode?Program::Failed:Program::Running));
    }
    puts("PASS C11 608 single-byte mutations, 21 ordered commands in RAM, VI failure, stale and malformed responses");
}
