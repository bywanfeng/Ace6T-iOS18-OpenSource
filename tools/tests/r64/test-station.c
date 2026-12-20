// SPDX-License-Identifier: BSD-2-Clause-Patent
// Real CoreFoundation. No host network services or real clocks.
#include <arpa/inet.h>
#include <fcntl.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include "fixture.inc"
#include "PlrStationService.h"
static int absent,v6Present,allRoutes;
static int storeError(void){return absent;}
static int automatic=1,custom,up=1,expired,route,sent,reports;
static uint64_t tick;
static CFStringRef device,selected;
static CFArrayRef list,order;
static CFMutableDictionaryRef global,assigned,dhcp,ip4,dns;
static CFDataRef option,classless;
static CFDateRef deadline;
static CFArrayRef copyMembers(CFTypeRef p){assert(p&&locked);return CFRetain(list);}
static CFArrayRef priority(CFTypeRef p){assert(p&&locked);return order;}
static CFStringRef identity(CFTypeRef p){assert(locked);return p;}
static CFTypeRef iface(CFTypeRef p){assert(locked&&p);return device;}
static CFTypeRef proto(CFTypeRef p,CFStringRef key){assert(locked&&p);return CFRetain(key);}
static CFDictionaryRef cfg(CFTypeRef p){
    assert(locked);
    if(CFEqual(p,CFSTR("DNS")))return custom?dns:NULL;
    assert(CFEqual(p,CFSTR("IPv4")));
    CFDictionarySetValue(ip4,CFSTR("ConfigMethod"),automatic?CFSTR("DHCP"):CFSTR("Manual"));
    return ip4;
}
static Boolean notify(CFTypeRef p){assert(locked&&CFEqual(p,device));sent++;return !fail;}
static CFPropertyListRef stateCopy(CFTypeRef store,CFStringRef key){
    assert(!store);
    if(CFEqual(key,CFSTR("State:/Network/Global/IPv4")))return absent?NULL:CFRetain(global);
    if(CFEqual(key,CFSTR("State:/Network/Global/IPv6")))return v6Present?CFRetain(global):NULL;
    assert(CFEqual(key,CFSTR("State:/Network/Service/current/IPv4")));
    return CFRetain(assigned);
}
static CFDictionaryRef info(CFTypeRef s,CFStringRef key){
    assert(!s&&CFEqual(key,selected));return CFRetain(dhcp);
}
static CFDataRef getOption(CFDictionaryRef s,UInt8 opt){assert(s==dhcp&&(opt==3||opt==6||opt==121));return opt==121?classless:option;}
static CFDateRef expires(CFDictionaryRef s){assert(s==dhcp);return expired?NULL:deadline;}
static void *symbol(void *handle,const char *key){
    assert(handle==&calls);
#define API(k,v) if(!strcmp(key,#k))return (void*)v
    API(SCError,storeError);API(SCNetworkSetCopyServices,copyMembers);API(SCNetworkServiceGetServiceID,identity);
    API(SCNetworkServiceGetInterface,iface);API(SCNetworkInterfaceGetBSDName,identity);
    API(SCNetworkServiceCopyProtocol,proto);API(SCNetworkProtocolGetEnabled,enabled);
    API(SCNetworkProtocolGetConfiguration,cfg);API(SCNetworkInterfaceForceConfigurationRefresh,notify);
    API(SCDynamicStoreCopyValue,stateCopy);API(SCDynamicStoreCopyDHCPInfo,info);
    API(DHCPInfoGetOptionData,getOption);API(DHCPInfoGetLeaseExpirationTime,expires);
    return resolve(handle,key);
}
static CFMutableDictionaryRef dict(void){
    return CFDictionaryCreateMutable(NULL,0,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks);
}
static CFArrayRef items(CFTypeRef a,CFTypeRef b){
    const void *v[]={a,b};return CFArrayCreate(NULL,v,!a?0:b?2:1,&kCFTypeArrayCallBacks);
}
struct PlrNetworkState {int primary,gateway,dns,configured;};
static struct PlrNetworkState status={1,1,1,1};
static int station(int fd,char *v){assert(fd==5);strlcpy(v,"en4",IFNAMSIZ);return up;}
static int station_routes(const char *n){if(!n)return allRoutes;assert(!strcmp(n,"en4"));return route;}
static struct PlrNetworkState station_state(const char *n,const char *id){
    assert(!strcmp(n,"en4")&&!strcmp(id,"current"));return status;
}
static int addrQuery(int fd,unsigned long op,struct ifreq *q){
    assert(fd==5&&op==SIOCGIFADDR);
    struct sockaddr_in a={0};
    a.sin_family=AF_INET;a.sin_addr.s_addr=inet_addr("192.0.2.10");
    memcpy(&q->ifr_addr,&a,sizeof a);return 0;
}
static int consoleOpen(const char *s,int flags){assert(s&&flags);reports++;return -1;}
#define ioctl addrQuery
#define dlsym symbol
#define open consoleOpen
#define clock_gettime_nsec_np(which) (tick*1000000)
#define is_dict plr_dict
#include "apply.inc"
#include "routes.inc"
#include "PlrStationRenew.h"
static void offer_routes(void) {
    // A 10.0.0.0/8 via the LAN gateway is not itself a default.
    const UInt8 valid[]={8,10,192,0,2,1, 0,192,0,2,1, 13,172,16,192,0,2,1};
    const UInt8 duplicate[]={0,192,0,2,1, 0,192,0,2,2};
    const UInt8 bad[]={0,192,0,2,1, 33,192,0,2,1,192,0,2,1};
    const UInt8 local[]={0,169,254,0,1};
    const UInt8 split[]={1,0,192,0,2,1, 1,128,192,0,2,1};
    CFDataRef saved=option;
    option=NULL;
#define EXPECT_ROUTE(buf,len,expected) do { \
    classless=CFDataCreate(NULL,buf,len); \
    assert(plr_offer(&calls,selected,&status,0)==(expected)); \
    CFRelease(classless);classless=NULL; \
} while (0)
    EXPECT_ROUTE(valid,sizeof valid,1);
    for (unsigned i=0;i<sizeof valid;i++) EXPECT_ROUTE(valid,i,i==11?1:0);
    UInt8 joined[6*44+5]; // IPConfiguration concatenates repeated option fragments.
    for (unsigned n=0;n<44;n++) {
        memcpy(joined+6*n,valid,6);
        joined[6*n+1]=(UInt8)(n+1);
    }
    memcpy(joined+6*44,valid+6,5);
    EXPECT_ROUTE(joined,sizeof joined,1);
    EXPECT_ROUTE(joined,sizeof joined-1,0);
    EXPECT_ROUTE(duplicate,sizeof duplicate,0);
    EXPECT_ROUTE(bad,sizeof bad,0);
    EXPECT_ROUTE(local,sizeof local,0);
    EXPECT_ROUTE(split,sizeof split,0);
    option=CFDataCreate(NULL,valid,1);
    EXPECT_ROUTE(valid,sizeof valid,0); // Do not repair on ambiguous option 3.
    CFRelease(option);option=saved;
#undef EXPECT_ROUTE
    struct PlrRoute h={0};
    h.size=sizeof h+16+20+4;h.version=5;h.index=5;h.addrs=7;h.flags=0x901;
    uint8_t raw[sizeof h+16+20+4]={0};
    uint8_t *dst=raw+sizeof h,*link=dst+16;
    dst[0]=16;dst[1]=AF_INET;link[0]=20;link[1]=AF_LINK;link[2]=5;
#define ASK() (memcpy(raw,&h,sizeof h),route_flags(raw,sizeof raw,5))
    assert(ASK()==1 && !plr_offer(&calls,selected,&status,1));
    h.flags|=0x1000000;assert(ASK()==2 && !plr_offer(&calls,selected,&status,2));
    link[2]=6;assert(!ASK());link[2]=5;
    link[5]=13;assert(!ASK());link[5]=0;
    dst[4]=10;assert(!ASK());dst[4]=0;
    h.flags|=2;assert(!ASK());h.flags=0x909;assert(!ASK());
    h.flags=0x1901;assert(!ASK());
    h.flags=0x901;link[0]=25;assert(ASK()==-1);
#undef ASK
    puts("PASS DHCP option 121 default, mixed prefixes, truncation and AF_LINK direct/scoped routes");
}
static void selectService(void) {
    struct PlrSelect a={current,copyMembers,identity,enabled,priority};
    CFMutableDictionaryRef all=dict(),entry=dict(),dev=dict();
    CFDictionarySetValue(dev,CFSTR("DeviceName"),device);
    CFDictionarySetValue(entry,CFSTR("Interface"),dev);
    CFStringRef result=NULL;
    locked=1;
    assert(!plr_choose(&a,device,all,device,&result)&&!result);
    CFDictionarySetValue(all,CFSTR("old"),entry);CFDictionarySetValue(all,selected,entry);
    const void *k[2];CFDictionaryGetKeysAndValues(all,k,NULL);
    list=items(k[1],NULL);
    assert(!plr_choose(&a,device,all,device,&result)&&CFEqual(result,k[1]));
    assert(!CFEqual(k[0],result));CFRelease(result);
#ifdef PLR_PINNED
    CFStringRef legacy=legacy_choose(all,device);
    assert(legacy&&CFEqual(legacy,k[0]));CFRelease(legacy);
#endif
    disabled=1;assert(plr_choose(&a,device,all,device,&result)==EBUSY&&!result);disabled=0;
    CFRelease(list);list=items(k[0],k[1]);
    assert(plr_choose(&a,device,all,device,&result)==EBUSY&&!result);
    order=items(k[1],k[0]);
    assert(!plr_choose(&a,device,all,device,&result)&&CFEqual(result,k[1]));CFRelease(result);
    CFRelease(order);order=NULL;CFRelease(list);list=items(CFSTR("other"),NULL);
    assert(plr_choose(&a,device,all,device,&result)==EBUSY&&!result);
    CFRelease(list);list=items(selected,NULL);
    locked=0;CFRelease(entry);CFRelease(all);CFRelease(dev);
}
int main(void){
    selected=CFSTR("current");device=CFSTR("en4");
    selectService();
    global=dict();assigned=dict();ip4=dict();dns=dict();dhcp=dict();
    deadline=CFDateCreate(NULL,CFAbsoluteTimeGetCurrent()+3600);
    CFDictionarySetValue(global,CFSTR("PrimaryInterface"),device);
    CFDictionarySetValue(global,CFSTR("PrimaryService"),selected);
    CFArrayRef arr=items(CFSTR("192.0.2.10"),NULL);
    CFDictionarySetValue(assigned,CFSTR("Addresses"),arr);CFRelease(arr);
    CFDictionarySetValue(dns,CFSTR("ServerAddresses"),CFSTR("manual"));
    const UInt8 good[]={192,0,2,1},bad[]={127,0,0,1};
    CFDataRef o=CFDataCreate(NULL,bad,4);assert(!plr_servers(o));CFRelease(o);
    o=CFDataCreate(NULL,good,3);assert(!plr_servers(o));CFRelease(o);
    option=CFDataCreate(NULL,good,4);
    offer_routes();
    const uint32_t ip=inet_addr("192.0.2.10");
    assert(!plr_need(&status,0,false,true)&&!plr_need(&status,-1,true,true));
    assert(!plr_need(&status,2,true,true));
    assert(plr_effective(&calls,selected,device,ip,true)&&!plr_effective(&calls,selected,device,ip+1,true));
#define CHECK(mask) plr_refresh(&calls,selected,device,"en4",5,ip,mask)
    CFRelease(list);list=items(selected,CFSTR("other-service"));
    assert(CHECK(1)==EAGAIN&&!sent);
    CFRelease(list);list=items(selected,NULL);
    busy=1;assert(CHECK(1)==EBUSY);busy=0;
    disabled=1;assert(CHECK(1)==ENOENT);disabled=0;
    up=0;assert(CHECK(1)==EAGAIN);up=1;
    automatic=0;assert(CHECK(1)==EAGAIN);automatic=1;
    expired=1;assert(CHECK(1)==EAGAIN);expired=0;
    status.primary=0;assert(CHECK(1)==EAGAIN);status.primary=1;
    route=2;assert(CHECK(1)==EAGAIN);route=1;
    status.dns=0;custom=1;assert(CHECK(2)==EAGAIN);custom=0;
    CFDictionarySetValue(global,CFSTR("PrimaryService"),CFSTR("new"));
    assert(CHECK(2)==EAGAIN);
    CFDictionarySetValue(global,CFSTR("PrimaryService"),selected);
    assert(!sent&&!locked);
    struct PlrRenew r={0};
#define SAMPLE(t) do { tick=(t);plr_check_lease(&r,&status,5,"en4","current",1,route); } while(0)
    SAMPLE(1);SAMPLE(5001);status.dns=1;SAMPLE(10001);status.dns=0;
    SAMPLE(15001);SAMPLE(20001);assert(!sent);SAMPLE(25001);
    assert(sent==1&&reports==1&&!locked);SAMPLE(30001);SAMPLE(35001);SAMPLE(40001);
    plr_cancel(&r,true);SAMPLE(44000);SAMPLE(49000);SAMPLE(54000);assert(sent==1);
    status.dns=1;route=0;fail=1;SAMPLE(155000);SAMPLE(160000);SAMPLE(165000);
    assert(sent==2&&reports==2&&!locked);SAMPLE(180000);SAMPLE(185000);SAMPLE(190000);
    assert(sent==2);plr_cancel(&r,true);
    assert(!plr_due(&r,300000,ip,1)&&!plr_due(&r,305000,ip+1,1)&&!plr_due(&r,310000,ip+1,1));
    assert(!plr_due(&r,330000,ip+1,1)&&!plr_due(&r,335000,ip+1,2));
    // A dispatch failure consumes the budget, a single lock conflict need not.
    r=(struct PlrRenew){0};fail=0;busy=1;
    SAMPLE(1);SAMPLE(5001);SAMPLE(10001);assert(sent==2);
    busy=0;SAMPLE(15001);SAMPLE(20001);SAMPLE(25001);assert(sent==3);
    for(unsigned i=0;i<120;++i)SAMPLE(30001+i*5000);
    assert(sent==3);
    r=(struct PlrRenew){0};busy=1;
    int logs=reports;
    for(unsigned i=0;i<120;++i)SAMPLE(1+i*5000);
    assert(sent==3&&reports==logs+2);
    unsigned missing=0;
    bool checked=false,busyRetry=false;
#define SETUP(x) plr_setup_recovery(x,&missing,&checked,&busyRetry,"en4","current")
    assert(SETUP(0)==-1&&SETUP(0)==EBUSY&&!calls);
    busy=0;
    assert(SETUP(0)==-1&&SETUP(1)==-1&&SETUP(0)==-1&&SETUP(0)==0&&calls==1);
    for(unsigned i=0;i<120;++i)assert(SETUP(0)==-1&&calls==1);
    missing=0;checked=busyRetry=false;busy=1;
    assert(SETUP(0)==-1&&SETUP(0)==EBUSY&&SETUP(0)==-1&&SETUP(0)==EBUSY);
    busy=0;assert(SETUP(0)==-1&&calls==1);
    puts("PASS bounded lock retry, repeated conflict and no replay after notification");
    fail=0;busy=0;route=0;
    status=(struct PlrNetworkState){0,0,0,1};
    assert(plr_need(&status,0,true,true)==1 && !plr_need(&status,0,false,true));
    assert(CHECK(1)==EAGAIN);
    absent=1003;assert(CHECK(1)==EAGAIN); // unknown/denied
    absent=1004;v6Present=1;assert(CHECK(1)==EAGAIN);
    v6Present=0;allRoutes=1;assert(CHECK(1)==EAGAIN);
    allRoutes=-1;assert(CHECK(1)==EAGAIN);
    allRoutes=0;
    CFRelease(list);list=items(selected,CFSTR("duplicate"));
    assert(CHECK(1)==EAGAIN);
    CFRelease(list);list=items(selected,NULL);
    assert(sent==3);
    r=(struct PlrRenew){0};
    SAMPLE(1);SAMPLE(5001);SAMPLE(10001);SAMPLE(15001);
    assert(sent==4 && !locked);
    // Sweep all active interfaces for a competing default, including VPN /1.
    struct PlrRoute h={0};h.size=sizeof h+16;h.index=5;h.addrs=1;h.flags=1;h.version=5;
    uint8_t raw[sizeof h+16]={0}; memcpy(raw,&h,sizeof h);
    uint8_t *dst=raw+sizeof h;dst[0]=16;dst[1]=AF_INET;
    assert(route_flags(raw,sizeof raw,UINT32_MAX)==1);
    dst[4]=128;assert(route_flags(raw,sizeof raw,UINT32_MAX)==1);
    dst[4]=192;assert(route_flags(raw,sizeof raw,UINT32_MAX)==0);
    dst[0]=17;assert(route_flags(raw,sizeof raw,UINT32_MAX)==-1);
    puts("PASS no primary, competing default and split route, no read permission, IPv6 and duplicate service");
    CFRelease(global);CFRelease(assigned);CFRelease(ip4);CFRelease(dns);CFRelease(dhcp);
    CFRelease(list);CFRelease(deadline);CFRelease(option);
    puts("PASS SC current-set order, ambiguity, lease/address binding, route and DNS retries, cooldown");
}
