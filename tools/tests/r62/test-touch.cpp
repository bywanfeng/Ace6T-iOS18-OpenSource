// SPDX-License-Identifier: BSD-2-Clause-Patent
// Actual workloop send method and polling logic, host-only IORegistry and HID.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstdarg>
#include <initializer_list>
#ifndef PLR_CLOCK_ONLY
#include "TouchRoute.hpp"
using SInt32=int32_t;
using IOReturn=int;
enum { kIOReturnSuccess=0, kIOReturnNotReady=-1, kIOReturnNoMemory=-2,
       kIODirectionNone=0, kIOHIDReportTypeInput=1 };
static int32_t generation;
static unsigned walks,events;
static uint8_t reports[1001][plrtouch::reportSize];
static bool attached=true,churn=false,oom=false;
static int result=0;
struct IORegistryEntry {static int32_t getGenerationCount(){return generation;}};
struct IOBufferMemoryDescriptor {
    static IOBufferMemoryDescriptor *withBytes(const uint8_t *bytes,size_t size,int){
        assert(size==62);
        if(events<1001)std::memcpy(reports[events],bytes,size);
        return oom?nullptr:new IOBufferMemoryDescriptor;
    }
    void release(){delete this;}
};
struct PlrTouchDevice {
    bool online=true;
    plrtouch::Route route{};
    static bool hasConsumer(PlrTouchDevice*,unsigned depth){
        assert(depth==4);
        ++walks;
        if(churn)++generation;
        return attached;
    }
    int handleReport(IOBufferMemoryDescriptor*,int type,int flags){
        assert(type==kIOHIDReportTypeInput && flags==0);
        ++events;
        return result;
    }
#ifdef PLR_PRIOR
#include "previous.inc"
#else
#include "consumer.inc"
#endif
};
#endif
static char output[8][256];
static unsigned lines,waits,sleeps;
static void IOLog(const char *format,...){
    assert(lines<8);
    va_list ap;va_start(ap,format);
    const int n=std::vsnprintf(output[lines++],sizeof output[0],format,ap);
    va_end(ap);
    assert(n>0 && n<255);
}
using event_t=void *;
enum {THREAD_WAITING=1,THREAD_UNINT=2,THREAD_CONTINUE_NULL=0};
static uint64_t now,due,late,hidUS;
static unsigned hidSeq;
static bool early;
static void absolutetime_to_nanoseconds(uint64_t t,uint64_t *ns){*ns=t*1000/24;}
static void nanoseconds_to_absolutetime(uint64_t ns,uint64_t *t){*t=ns*24/1000;}
static uint64_t mach_absolute_time(){return now;}
static unsigned plr_last_hid(uint64_t,uint64_t *us){*us=hidUS;return hidSeq;}
static int assert_wait_deadline(event_t event,int mode,uint64_t until){
    assert(event && mode==THREAD_UNINT && until>=now+6000);
    due=until;++waits;return THREAD_WAITING;
}
static void thread_block(int mode){
    assert(mode==THREAD_CONTINUE_NULL);
    if(!early)now=due+late;
}
static void IOSleep(unsigned ms){assert(ms==2 || ms==4);now+=ms*24000;++sleeps;}
#include "poll.inc"
#ifndef PLR_CLOCK_ONLY
static void replay(const char *file) {
    PlrTouchDevice dev{};
    auto &r=dev.route;
    assert(r.open({1272,2800,1272,2800,plrtouch::View::Proportional},{&dev,dev.send}));
    uint8_t id=0;
    uint16_t y=10;
    auto input=[&](uint16_t x){return r.publish(1,&x,&y,&id);};
    for(unsigned i=1;i<=1000;i++)assert(input(i).accepted());
    assert(events==1000 && r.held());
    assert(!input(1000).sent);
    assert(r.release().accepted() && events==1001);
    FILE *stream=std::fopen(file,"wb");
    assert(stream && std::fwrite(reports,1,sizeof reports,stream)==sizeof reports);
    assert(std::fclose(stream)==0);
#ifdef PLR_PRIOR
    assert(walks==1001);
    puts("PASS previous send path, 1001 accepted HID reports with 1001 lookups");
#else
    assert(walks==1);
    assert(input(1).accepted() && walks==2);
    ++generation; attached=false;
    assert(input(2).output==kIOReturnNotReady && walks==3 && events==1002);
    assert(input(2).output==kIOReturnNotReady && walks==4); // Never cache a miss.
    attached=true; churn=true;
    assert(input(2).accepted() && walks==5);
    churn=false;
    assert(input(3).accepted() && walks==6);
    assert(input(4).accepted() && walks==6);
    oom=true;
    assert(input(5).output==kIOReturnNoMemory && walks==6);
    oom=false;
    assert(input(5).accepted() && walks==7);
    result=-80;
    assert(r.release().output==-80 && r.fullReleasePending());
    result=0;
    plrtouch::ReleaseTimer timer{};
    assert(timer.fire(r).accepted() && walks==8 && !r.held());
    assert(input(8).accepted() && walks==9);
    assert(r.close().accepted());
    assert(r.stats().accepted==1009 && r.stats().rejected==4);
    puts("PASS 1001 accepted HID reports with 1 stable lookup; lift, reattach, mid-walk change, OOM and rejected lift retry");
#endif
}
#endif
static void accept(TouchPoll &p,uint64_t a,uint64_t read,uint64_t hid,uint64_t end,bool held=true){
    hidUS=hid;
    ++hidSeq;
    now=end*24;
    p.sample(a*24,read*24,now,1,true,true,held);
}
static void cadence(){
    TouchPoll poll{};poll.configure();
    assert(poll.step==24000);
    for(unsigned i=0;i<1000;i++)poll.pause(4);
    assert(sleeps==1000 && !waits);
    accept(poll,5000000,5000100,5000260,5000300);
    for(unsigned i=1;i<=8;i++){
        poll.pause(i==1?2:4);
        assert(now==24ull*(5000000+1000*i));
    }
    poll.pause(4);
    assert(!poll.slot && sleeps==1001 && waits==8);
    // No movement. Duplicates, invalid packets, rejected reports, other
    // commands and lift cannot renew the active window.
    for(int kind=0;kind<5;kind++){
        TouchPoll p{};p.configure();
        accept(p,100,200,300,350);
        p.sample(400*24,450*24,500*24,kind==1?-71:kind==2?0:1,kind!=3,false,kind!=4);
        assert(!p.slot && !p.deadline(600*24));
    }
    TouchPoll stepped{};stepped.configure();
    hidSeq=0;
    accept(stepped,100,300,390,405);
    stepped.pause(2);
    assert(now==1100*24);
    accept(stepped,1100,2200,2300,2400);
    late=250*24;
    stepped.pause(2);
    assert(now==3350*24 && stepped.skipped==1);
    accept(stepped,3350,3460,3500,3600);
    late=0;
    stepped.pause(2);
    assert(now==4100*24);
    accept(stepped,4100,4200,4300,4350,false);
    assert(!stepped.slot && stepped.stats[0].total==3 && stepped.stats[1].total==3);
    assert(stepped.stats[2].total==4 && stepped.stats[3].total==4 && stepped.stats[4].total==3);
    assert(stepped.stats[0].peak==2250 && stepped.stats[1].peak==1910 && stepped.stats[4].peak==250);
    assert(stepped.stats[0].bins[0]==1 && stepped.stats[0].bins[1]==1 && stepped.stats[0].bins[2]==1);
    stepped.report();
    assert(lines==7 && stepped.batch==1 && !stepped.reads && stepped.step==24000);
    assert(!strcmp(output[0],"PLR touchio v1 first_us=100 last_us=4350 reads=4 accepted=4 errors=0 fast=3 read_peak_us=1100 dispatch_peak_us=200\n"));
    assert(!strcmp(output[1],"PLR touchstat v1 n=1 kind=0 total=3 bins=1,1,1,0,0,0,0 peak_us=2250\n"));
    assert(!strcmp(output[6],"PLR touchmark v1 n=1 hid=2 attn_us=1100 read_us=2200 hid_us=2300 skipped=1 unpaired=0\n"));
    for(unsigned i=0;i<lines;i++)std::fputs(output[i],stdout);
    assert(!stepped.slowSeq && !stepped.stats[0].total);
    TouchPoll bad{};bad.configure();
    accept(bad,100,200,190,300); // stale HID
    accept(bad,1100,1200,1510,1500); // after return
    assert(bad.unpaired==2 && !bad.stats[1].total && !bad.stats[3].total);
    bad.resetClock();
    accept(bad,2000,2100,2200,2300);
    assert(!bad.deadline(1000000*24) && !bad.slot && bad.skipped==8);
    accept(bad,1000,1100,1200,1300);
    assert(!bad.deadline(1));
    bad.sample(UINT64_MAX-50,UINT64_MAX-40,UINT64_MAX-30,1,true,true,true);
    assert(!bad.slot);
    accept(bad,100,200,300,400);
    early=true;bad.pause(2);early=false;
    assert(!bad.slot && now==(400+2000)*24);
    for(unsigned lag=0;lag<=20000;lag++){
        TouchPoll p{};p.configure();
        accept(p,100,101,102,103);
        uint64_t t=(100+lag)*24ull;
        auto d=p.deadline(t);
        if(lag>7750)assert(!d && !p.slot);
        else assert(d>=t+250*24 && d<=t+1250*24 && d<=8100*24 && (d-100*24)%24000==0);
    }
    // Synthetic, continually asserted FIFO. Deliver every single report
    // separately under fixed processing costs, including an explicit up.
    for(unsigned cost:{300u,1100u,2450u}){
        TouchPoll p{};p.configure();
        now=1000*24;
        for(unsigned i=0;i<1001;i++){
            uint64_t begin=now/24;
            accept(p,begin,begin+cost/2,begin+cost-1,begin+cost,i<1000);
            if(i<1000)p.pause(2);
        }
        unsigned period=(cost+250+999)/1000*1000;
        assert(p.accepted==1001 && p.stats[1].total==1000 && p.stats[1].peak==period && !p.slot);
        std::printf("SYNTHETIC cost_us=%u reports=1001 fixed_wait_period_us=%u absolute_period_us=%u\n",
                    cost,cost+2000,period);
    }
    puts("PASS absolute schedule, 20001 lag cases, 24-tick/us clock, 8 ms cap, no catch-up, lift and stale stamp");
}
int main(int argc,char **argv){
    assert(argc==2);
#ifdef PLR_CLOCK_ONLY
    (void)argv;
#else
    replay(argv[1]);
#endif
#ifndef PLR_PRIOR
    cadence();
#else
    (void)cadence;
#endif
}
