// SPDX-License-Identifier: BSD-2-Clause-Patent
// Main loop, actual expanded pinned registrar, real CoreFoundation. Replace
// all SC, route table, interface, console and timing calls by RAM fixtures.
// No network requests or changes to the host's network preferences.
#include <arpa/inet.h>
#include <net/if.h>
#include <net/route.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <setjmp.h>
#include <SystemConfiguration/SCDynamicStore.h>
#include <dispatch/dispatch.h>
#include "bootstrap.inc"
enum Mode { Healthy, MissingDns, Infinite, Partial, Switch, NoPrimary, Changed,
            Manual, DeniedSetup, ExplicitRank, AbsentTime, FutureTime,
            FiniteMissingEnd, NewLocation, LateRenew, ApplyFailed, Detached,
            GlobalPolicy, BadStart, BadEnd, LinkReset, NoRouter, ScopedNoRouter, ScopedOnLock,
            RankDenied, SetupNoRouter, SplitVpn, ExplicitInfinite, ManualDns };
static enum Mode mode;
static jmp_buf done;
static FILE *sink;
static int sec,refreshes,first,oldQueries,changed;
enum { ASSOCIATED=139, ADDRESSED=142 };
static CFMutableDictionaryRef all,entry,device,ipv4,global,state,lease,servers,policy;
static CFDataRef server;
static bool active(void){return sec>=ASSOCIATED && !(mode==LinkReset && sec>=148 && sec<=158);}
static bool noPrimary(void){return mode==NoPrimary || mode==ExplicitRank || mode==GlobalPolicy ||
    mode==NoRouter || mode==ScopedNoRouter || mode==ScopedOnLock || mode==RankDenied ||
    mode==SetupNoRouter || mode==SplitVpn;}
static CFTypeRef agent(CFTypeRef p){assert(locked && p);return CFSTR("en0");}
static CFTypeRef protocol(CFTypeRef p,CFStringRef k){assert(p && locked);return CFRetain(k);}
static CFDictionaryRef config(CFTypeRef p){assert(p && locked);return CFEqual(p,CFSTR("DNS"))?(mode==ManualDns?servers:NULL):ipv4;}
static Boolean refresh(CFTypeRef p){
    assert(locked && active() && p && CFEqual(p,CFSTR("en0")));
    if (!refreshes++) first=sec;
    return mode!=LateRenew;
}
static SCDynamicStoreRef store(CFAllocatorRef a, CFStringRef name, SCDynamicStoreCallBack cb,SCDynamicStoreContext *ctx){
    assert(!a && name && !cb && !ctx);
    return (SCDynamicStoreRef)CFRetain(settings);
}
static CFPropertyListRef copyKey(CFTypeRef session,CFStringRef k){
    assert(k && (!session || session==settings));
    lastError=1004;
    if(CFEqual(k,CFSTR("State:/Network/Global/IPv4")))return noPrimary()?NULL:CFRetain(global);
    if(CFEqual(k,CFSTR("State:/Network/Global/IPv6")))return NULL;
    if (CFStringHasSuffix(k,CFSTR("/Interface"))) return CFRetain(device);
    if (CFStringHasSuffix(k,CFSTR("/DNS")))return mode==Healthy?CFRetain(servers):NULL;
    if (CFStringHasSuffix(k,CFSTR("/IPv4"))) {
        if(CFStringHasPrefix(k,CFSTR("Setup:"))){
            if(mode==DeniedSetup){lastError=1003;return NULL;}
            return mode==Partial || mode==ApplyFailed?NULL:CFRetain(ipv4);
        }
        if (mode==Changed && locked && !session && !changed++) {lastError=1003;return NULL;}
        return CFRetain(state);
    }
    if(CFStringHasPrefix(k,CFSTR("Setup:")))return CFRetain(entry);
    if(CFStringHasPrefix(k,CFSTR("State:"))){
        if(mode==RankDenied){lastError=1003;return NULL;}
        return mode==GlobalPolicy || mode==ScopedNoRouter || (mode==ScopedOnLock && locked)?CFRetain(policy):NULL;
    }
    assert(0);
}
static CFDictionaryRef dhcp(CFTypeRef store,CFStringRef key) {
    assert(!store && key);
    if(!member || !CFEqual(key,member)){++oldQueries;return NULL;}
    return CFRetain(lease);
}
static CFDataRef option(CFDictionaryRef s,UInt8 code){
    assert(s==lease && (code==3 || code==6));return server;
}
static CFDateRef expiry(CFDictionaryRef s){assert(s==lease);return CFDictionaryGetValue(s,CFSTR("LeaseExpirationTime"));}
static CFPropertyListRef typedCopy(SCDynamicStoreRef session,CFStringRef key){return copyKey(session,key);}
static void *symbol(void *h,const char *n,const char *caller){
    if (!strcmp(n,"SCDynamicStoreCopyValue") && (!strcmp(caller,"station_state") || !strcmp(caller,"plr_namer_step")))
        return (void*)typedCopy;
#define MAP(k,f) if(!strcmp(#k,n))return (void*)f
    MAP(SCDynamicStoreCopyValue,copyKey);MAP(SCDynamicStoreCreate,store);
    MAP(SCDynamicStoreCopyDHCPInfo,dhcp);MAP(DHCPInfoGetOptionData,option);
    MAP(DHCPInfoGetLeaseExpirationTime,expiry);MAP(SCNetworkInterfaceGetBSDName,id);
    MAP(SCNetworkServiceGetInterface,agent);MAP(SCNetworkServiceCopyProtocol,protocol);
    MAP(SCNetworkProtocolGetEnabled,enabled);MAP(SCNetworkProtocolGetConfiguration,config);
    MAP(SCNetworkInterfaceForceConfigurationRefresh,refresh);
    return resolve(h,n);
}
static int ifaceQuery(int fd, unsigned long op, void *p) {
    assert(fd==99);
    if(op==SIOCGIFMEDIA){
        struct ifmediareq *r=p;
        assert(!strcmp(r->ifm_name,"en0"));
        r->ifm_current=0x80;r->ifm_status=1+(active()?2:0);return 0;
    }
    struct ifreq *r=p;
    assert(!strcmp(r->ifr_name,"en0"));
    if(op==SIOCGIFFLAGS){r->ifr_flags=IFF_UP;return 0;}
    assert(op==SIOCGIFADDR);
    if(sec<ADDRESSED || !active())return -1;
    struct sockaddr_in a={0};a.sin_family=AF_INET;a.sin_addr.s_addr=inet_addr("192.0.2.10");
    memcpy(&r->ifr_addr,&a,sizeof a);return 0;
}
static int routes(const int *key,unsigned length,void *buf,size_t *n,void *set,size_t len){
    assert(length==6 && key[1]==PF_ROUTE && !set && !len);
    uint8_t raw[sizeof(struct rt_msghdr)+36]={0};
    struct rt_msghdr h={0};h.rtm_version=RTM_VERSION;h.rtm_msglen=sizeof raw;
    h.rtm_flags=RTF_UP|RTF_GATEWAY;h.rtm_index=4;h.rtm_addrs=7;
    memcpy(raw,&h,sizeof h);
    uint8_t *dst=raw+sizeof h;
    dst[0]=dst[16]=16;dst[1]=dst[17]=AF_INET;dst[20]=192;dst[23]=1;
    if(noPrimary())dst[4]=mode==SplitVpn?128:192;
    if(buf){assert(*n==sizeof raw);memcpy(buf,raw,sizeof raw);}
    *n=sizeof raw;return 0;
}
static struct if_nameindex ports[]={{4,"en0"},{0,NULL}};
static unsigned pauseStep(unsigned arg) {
    assert(arg==1 && !locked);
    if (++sec>=360) longjmp(done,1);
    if(sec==149) {
        if(mode==Switch) {
            member=CFSTR("B");setID=CFSTR("new");
            CFDictionarySetValue(global,CFSTR("PrimaryService"),member);
        } else if(mode==NewLocation) setID=CFSTR("new");
        else if(mode==Detached) member=NULL;
    }
    return 0;
}
#define socket(a,b,c) 99
#define open(a,b) (-1)
#define fopen(a,b) sink
#define ioctl ifaceQuery
#define if_nameindex() ports
#define if_freenameindex(p) ((void)(p))
#define if_nametoindex(p) 4u
#define sysctl routes
#define dlsym(h,n) symbol(h,n,__func__)
#define dlopen(a,b) ((void*)&locked)
#define dlclose(p) ((void)(p))
#define sleep pauseStep
#define dispatch_async_f(q,c,f) ((void)(f))
#define clock_gettime_nsec_np(type) ((uint64_t)(1001+sec)*1000000000u)
#define main stationWorker
#include "PlrWifiConfig.c"
#undef main
static void run(enum Mode what, const char *label, int count, int applies) {
    mode=what;refreshes=first=oldQueries=changed=sec=applied=added=committed=locked=0;
    fail=mode==ApplyFailed;
    sets=1;member=CFSTR("A");setID=CFSTR("home");
    settings=dict();all=dict();entry=dict();device=dict();ipv4=dict();global=dict();
    state=dict();lease=dict();servers=dict();policy=dict();
    CFDictionarySetValue(device,CFSTR("DeviceName"),CFSTR("en0"));
    CFDictionarySetValue(ipv4,CFSTR("ConfigMethod"),mode==Manual?CFSTR("Manual"):CFSTR("DHCP"));
    CFDictionarySetValue(entry,CFSTR("IPv4"),ipv4);
    CFDictionarySetValue(entry,CFSTR("Interface"),device);
    CFDictionarySetValue(policy,CFSTR("PrimaryRank"),CFSTR("Scoped"));
    if(mode==ExplicitRank || mode==SetupNoRouter)CFDictionarySetValue(entry,CFSTR("PrimaryRank"),CFSTR("Never"));
    CFDictionarySetValue(all,member,entry);
    CFDictionarySetValue(all,CFSTR("B"),entry);
    CFDictionarySetValue(settings,CFSTR("NetworkServices"),all);
    CFDictionarySetValue(global,CFSTR("PrimaryInterface"),CFSTR("en0"));
    CFDictionarySetValue(global,CFSTR("PrimaryService"),member);
    const void *values[]={CFSTR("192.0.2.10")};
    CFArrayRef arr=CFArrayCreate(NULL,values,1,&kCFTypeArrayCallBacks);
    CFDictionarySetValue(state,CFSTR("Addresses"),arr);
    CFDictionarySetValue(servers,CFSTR("ServerAddresses"),arr);
    CFRelease(arr);
    if(mode!=NoRouter && mode!=ScopedNoRouter && mode!=ScopedOnLock &&
       mode!=RankDenied && mode!=SetupNoRouter && mode!=SplitVpn)
        CFDictionarySetValue(state,CFSTR("Router"),CFSTR("192.0.2.1"));
    UInt8 data[]={192,0,2,1};server=CFDataCreate(NULL,data,sizeof data);
    CFAbsoluteTime now=CFAbsoluteTimeGetCurrent();
    CFDateRef begin=CFDateCreate(NULL,now+(mode==FutureTime?600:-10));
    CFDateRef end=CFDateCreate(NULL,now+3600);
    if(mode!=AbsentTime)CFDictionarySetValue(lease,CFSTR("LeaseStartTime"),begin);
    if(mode!=Infinite && mode!=ExplicitInfinite && mode!=FiniteMissingEnd && mode!=AbsentTime)
        CFDictionarySetValue(lease,CFSTR("LeaseExpirationTime"),end);
    if(mode==FiniteMissingEnd)CFDictionarySetValue(lease,CFSTR("Option_51"),server);
    if(mode==ExplicitInfinite){
        const UInt8 duration[]={255,255,255,255};
        CFDataRef data=CFDataCreate(NULL,duration,sizeof duration);
        CFDictionarySetValue(lease,CFSTR("Option_51"),data);CFRelease(data);
    }
    if(mode==BadStart)CFDictionarySetValue(lease,CFSTR("LeaseStartTime"),CFSTR("bad"));
    if(mode==BadEnd)CFDictionarySetValue(lease,CFSTR("LeaseExpirationTime"),CFSTR("bad"));
    CFRelease(begin);CFRelease(end);
    sink=tmpfile();assert(sink);
    if(!setjmp(done)) {stationWorker();assert(0);}
    fclose(sink);
    printf("%s refresh=%d apply=%d first=%d stale_service_reads=%d\n",label,refreshes,applied,first,oldQueries);
    assert(!committed && !added && !locked);
#ifdef R65
    (void)count;(void)applies;
    if(mode==Switch || mode==Infinite || mode==NoPrimary || mode==Changed)
        assert(!refreshes && !applied);
    if(mode==Switch) assert(oldQueries>0);
    if(mode==Healthy || mode==ManualDns || mode==SplitVpn)assert(!refreshes);
    if(mode==ScopedNoRouter || mode==ScopedOnLock || mode==RankDenied || mode==SetupNoRouter)
        assert(refreshes==1 && !applied);
    if(mode==MissingDns || mode==FutureTime) assert(refreshes==1);
#else
    assert(refreshes==count && applied==applies && !oldQueries);
    if(mode==Switch || mode==NewLocation)assert(first>=159);
    if(mode==LinkReset)assert(first>=169);
    if(mode==Changed)assert(first>=167);
#endif
    CFRelease(server);CFRelease(policy);CFRelease(servers);CFRelease(lease);
    CFRelease(state);CFRelease(global);CFRelease(ipv4);CFRelease(device);
    CFRelease(entry);CFRelease(all);CFRelease(settings);
}
int main(void){
#define CASE(mode,n,m) run(mode,#mode,n,m)
    CASE(Healthy,0,0);CASE(MissingDns,1,0);CASE(Infinite,1,0);CASE(Partial,0,1);
    CASE(Switch,1,0);CASE(NoPrimary,1,0);CASE(Changed,1,0);CASE(Manual,0,0);
    CASE(DeniedSetup,0,0);CASE(ExplicitRank,0,0);CASE(AbsentTime,0,0);CASE(FutureTime,0,0);
    CASE(FiniteMissingEnd,0,0);CASE(NewLocation,1,0);CASE(LateRenew,1,0);CASE(ApplyFailed,0,1);
    CASE(Detached,0,0);CASE(GlobalPolicy,0,0);CASE(BadStart,0,0);CASE(LinkReset,1,0);
    CASE(NoRouter,1,0);CASE(ScopedNoRouter,0,0);CASE(ScopedOnLock,0,0);
    CASE(RankDenied,0,0);CASE(SetupNoRouter,0,0);CASE(SplitVpn,0,0);
    CASE(ExplicitInfinite,1,0);CASE(ManualDns,0,0);
#ifndef R65
    CASE(BadEnd,0,0);
#endif
    return 0;
}
