// SPDX-License-Identifier: BSD-2-Clause-Patent
// EXCLUSIVELY a host-side test. All SMEM, mutex and doorbell calls operate on
// private arrays. The only data exchange is a synthetic APM status and QRTR.
#if defined(KERNEL) || defined(NDEBUG)
#error Needs a host build with assertions
#endif
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <errno.h>
#include "Adsp/QcomSmem.h"
#include "Adsp/QcomGlink.h"
#include "Adsp/ShengGpr.h"
#include "PlrAudioDiagnostic.hpp"
#include "PlrMotion.hpp"
static const char *test;
static bool mode(const char *name) {return !strcmp(test,name);}
static uint64_t clockNs;
static uint64_t mach_absolute_time(){return clockNs;}
static void nanoseconds_to_absolutetime(uint64_t n,uint64_t *t){*t=n;}
static void absolutetime_to_nanoseconds(uint64_t t,uint64_t *n){*n=t;}
static bool PE_parse_boot_argn(const char *k,unsigned *v,unsigned n){
    assert(n==sizeof(*v));
    assert(!strcmp(k,"plr-motion")||!strcmp(k,"ace6t-adsp-tfa-rpc"));
    *v=strcmp(k,"plr-motion")&&!strcmp(test,"not_requested")?0:1;
    return true;
}
using DTEntry=unsigned;
static constexpr int kSuccess=0;
static int SecureDTLookupEntry(void *,const char *path,DTEntry *n) {
    assert(!strcmp(path,"/chosen/memory-map"));*n=1;return mode("no_map")?1:0;
}
static int SecureDTGetProperty(DTEntry n,const char *key,const void **p,unsigned *z){
    assert(n==1&&!strcmp(key,"AudioPdHeap"));
    static uint64_t pair[]={0xc1f40000ULL,3ULL<<20};
    if(mode("wrong_size")) pair[1]=12ULL<<20;
    if(mode("outside_heap")) pair[0]=0x80000000;
    if(mode("zero_heap")) pair[0]=pair[1]=0;
    *p=pair;*z=16;return mode("missing_heap")?1:0;
}
static uint64_t phaseStart;
static unsigned phase,seen;
static void IOLog(const char *fmt,...){
    va_list ap;va_start(ap,fmt);
    if(!strncmp(fmt,"PLR audio",9)){
        va_list dup;va_copy(dup,ap);phase=va_arg(dup,unsigned);va_end(dup);
        if(phase==1) phaseStart=clockNs;
        ++seen;vprintf(fmt,ap);
    }
    else if(!strncmp(fmt,"PLR apm",7))vprintf(fmt,ap);
    va_end(ap);
}
#include "PlrMotion.cpp"
void plr_motion_submit(unsigned,const plrmotion::Sample &){assert(false);}
void plr_motion_stop_hid(){}
namespace fake {
constexpr unsigned bytes=0x200000,toc=bytes-0x1000,part=0x2000,len=0x18000;
alignas(8) static uint32_t words[bytes/4],hardware[2][1024];
static uint32_t &word(unsigned at){assert(!(at%4)&&at<bytes);return words[at/4];}
static void init(){
    word(toc)=0x434f5424;word(toc+4)=word(toc+8)=1;
    word(toc+32)=part;word(toc+36)=len;word(toc+44)=2u<<16;word(toc+48)=32;
    word(part)=0x54525024;word(part+4)=2u<<16;word(part+8)=len;
    word(part+12)=mode("smem_corrupt")?48:32;
    word(part+16)=mode("smem_full")?32:len;
}
}
static void IOSleep(unsigned ms);
static void IODelay(unsigned us){clockNs+=1000ULL*us;}
struct Ace6tIoWindow{
    volatile uint8_t *bytes=nullptr;
    bool open(uint64_t request,size_t span){
        void *p=nullptr;
        if(request==0x81d00000 && span==sizeof(fake::words)) p=fake::words;
        if(request==0x01f43000 && span==4096)p=fake::hardware[0];
        if(request==0x01106000 && span==4096)p=fake::hardware[1];
        assert(p);bytes=static_cast<uint8_t *>(p);return true;
    }
    uint32_t read(uint32_t off) const{assert(off==0);return mode("busy")?2:fake::hardware[0][0];}
    void write(uint32_t off,uint32_t n) const{
        if(off==0){assert(n<=1);fake::hardware[0][0]=n;}
        else {assert(off==12&&n==(3u<<16));fake::hardware[1][3]=n;}
    }
};
#include "smem.inc"
namespace active {
#include "observe.inc"
}
static Ace6tSmemBus *bus;
static QcomGlink peer{};
static QcomGlinkChannel *rpc,*service;
static uint8_t rpcbuf[2048],svcbuf[4096],motionbuf[4096];
static unsigned requests,rpcdata,sleeps;
static void getRpc(void*, QcomGlinkChannel *,const uint8_t *,uint32_t){++rpcdata;assert(false);}
static void rawCommand(uint32_t one,uint32_t two){
    auto &fifo=peer.tx;
    auto pos=*fifo.head;assert(qcom_glink_tx_avail(&fifo)>=8&&pos+8<=fifo.length);
    auto *at=reinterpret_cast<volatile uint32_t *>(fifo.data+pos);
    at[0]=one;at[1]=two;*fifo.head=(pos+8)%fifo.length;
}
static void getGpr(void*,QcomGlinkChannel *ch,const uint8_t *d,uint32_t n){
    GprPacket req{};assert(!gpr_decode(d,n,&req)&&req.opcode==GPR_OP_APM_GET_SPF_STATE);
    ++requests;if(mode("no_reply"))return;
    GprPacket r{};
    r.dst_domain=mode("wrong_dst")?GPR_DOMAIN_MODEM:GPR_DOMAIN_APPS;
    r.src_domain=GPR_DOMAIN_ADSP;
    r.src_port=mode("wrong_src")?99:req.dst_port;
    r.dst_port=req.src_port;r.token=mode("stale")?req.token-1:req.token;
    r.opcode=mode("basic_error")?GPR_OP_BASIC_RESULT:GPR_OP_APM_SPF_STATE;
    uint32_t data[]={mode("basic_error")?req.opcode:mode("not_ready")?0u:1u,19};
    uint8_t buf[64]{};
    unsigned len=gpr_encode(buf,sizeof(buf),&r,data,mode("basic_error")?8:4);
    assert(len && !qcom_glink_send(&peer,ch,buf,len));
    if(mode("broken_after"))rawCommand(0xffff,0);
    if(mode("reconnected"))rawCommand(QCOM_GLINK_CLOSE|(uint32_t(ch->lcid)<<16),0);
}
static bool initPeer;
static void launchPeer(){
    uint32_t n=0;auto *desc=reinterpret_cast<volatile uint32_t *>(bus->item(478,n));assert(n==32);
    auto *rx=bus->item(479,n);assert(n==0x4000);auto *tx=bus->item(480,n);assert(n==0x4000);
    qcom_glink_init(&peer,{&desc[3],&desc[2],tx,n},{&desc[1],&desc[0],rx,n},nullptr,nullptr);
    QcomGlinkClient gpr{nullptr,getGpr},ignored{};
    if(!mode("no_service"))
        service=qcom_glink_channel(&peer,"adsp_apps",512,mode("no_intent")?0:4,svcbuf,&gpr,nullptr,1);
    assert(qcom_glink_channel(&peer,"IPCRTR",1024,4,motionbuf,&ignored,nullptr,1));
    if(mode("broken_before"))rawCommand(0xffff,0);
    initPeer=true;
}
static void IOSleep(unsigned ms){
    ++sleeps;assert(sleeps<20000);
    if(!initPeer)launchPeer();
    if(mode("oversleep")&&phase==1&&(clockNs-phaseStart)/1000000==2990) ms+=100;
    if(mode("oversleep_apm")&&sleeps==2)ms+=4000;
    if(!mode("frozen")||phase!=1)clockNs+=1000000ULL*ms;
    uint64_t rel=phase==1?(clockNs-phaseStart)/1000000:0;
    if(mode("broken_rpc")&&phase==1&&rel==25)rawCommand(0xffff,0);
    bool arm=!mode("never_rpc")&&!mode("frozen")&&!mode("broken_rpc");
    if(mode("late_rpc"))arm=rel>=50;
    if(mode("boundary"))arm=rel>=2995;
    if(mode("oversleep"))arm=rel>=2990;
    if(mode("distant"))arm=rel>=3050;
    if(!rpc&&arm){
        QcomGlinkClient c{nullptr,getRpc};
        rpc=qcom_glink_channel(&peer,"fastrpcglink-apps-dsp",mode("silent_intent")?16:128,
                              mode("empty_intent")?0:4,rpcbuf,&c,nullptr,!mode("both_passive"));
        assert(rpc);
    }
    assert(qcom_glink_poll(&peer)>=0);
}
int main(int argc,char **argv){
    assert(argc==2);test=argv[1];fake::init();
    Ace6tSmemBus sm;bus=&sm;assert(!sm.open(2));
    if(!mode("busy")&&!mode("smem_full")&&!mode("smem_corrupt"))assert(!sm.allocate(480,0x4000));
    active::store(active::Stage,active::FirmwareReady);
    int rc=active::queryApm(sm,!mode("ineligible"));assert(rc!=0&&seen>0&&!rpcdata);
    unsigned eligibleIntents=0,open=0,gprUp=0;
    for(const auto &ch:active::link.channel){
        if(!strcmp(ch.name,"adsp_apps"))gprUp=ch.up;
        if(strcmp(ch.name,"fastrpcglink-apps-dsp"))continue;
        assert(ch.initiator==0);open=ch.up;
        for(const auto &r:ch.remote) eligibleIntents+=r.valid&&!r.busy&&r.size>=40;
    }
    printf("rc=%d stage=%u ms=%llu apm_req=%u answer=%u err=%u tmout=%u ignored=%u broken=%d gpr_up=%u rpc_up=%u tx40=%u rpc_bytes=0\n",
      rc,active::adspTrace[active::Stage],(unsigned long long)(clockNs/1000000),requests,
      active::apm.answers,active::apm.errors,active::apm.timeouts,active::apm.ignored,active::link.broken,
      gprUp,open,eligibleIntents);
}
