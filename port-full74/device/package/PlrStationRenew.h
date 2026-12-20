// SPDX-License-Identifier: BSD-2-Clause-Patent
// A refresh requests a new DHCP evaluation by the native client. Do not
// install routes, supply DNS addresses or rewrite a user's preferences.
#pragma once
struct PlrRenew {
    uint64_t started, last, retryAfter;
    uint32_t addr;
    unsigned issue, matches;
    bool attempted, busyRetry;
};
static void plr_cancel(struct PlrRenew *r, bool newLink) {
    r->started=r->last=0;
    r->addr=r->issue=r->matches=0;
    if (newLink) r->attempted=r->busyRetry=false;
}
// Three identical snapshots over at least ten seconds. Unknown or repaired
// state interrupts the run. Changes of lease alone do not reset the budget.
static bool plr_due(struct PlrRenew *r,uint64_t now,uint32_t ip,unsigned issue) {
    if (!ip || !issue || r->attempted || now<r->retryAfter) {
        plr_cancel(r,false); return false;
    }
    if (!r->matches || ip!=r->addr || issue!=r->issue || now<=r->last ||
        now-r->last>15000) {
        r->addr=ip; r->issue=issue; r->started=now; r->matches=1;
    } else if (r->matches<3) ++r->matches;
    r->last=now;
    if (r->matches!=3 || now-r->started<10000) return false;
    r->attempted=true; r->retryAfter=now+120000;
    return true;
}
static bool plr_unicast(const UInt8 *v) {
    return v[0]!=0 && v[0]!=127 && v[0]<224 && !(v[0]==169 && v[1]==254);
}
static bool plr_servers(CFDataRef data) {
    if (!data || CFGetTypeID(data)!=CFDataGetTypeID()) return false;
    CFIndex n=CFDataGetLength(data);
    if (n<4 || n>252 || n%4) return false;
    const UInt8 *v=CFDataGetBytePtr(data);
    for (CFIndex i=0;i<n;i+=4)
        if (!plr_unicast(v+i)) return false;
    return true;
}
// When option 3 is absent, Apple's DHCP publisher also accepts an IPv4
// default from option 121. Use only a single explicit /0 with a unicast
// next hop. Parse the entire option before acting, including joined fragments.
static bool plr_classless_default(CFDataRef data) {
    if (!data || CFGetTypeID(data)!=CFDataGetTypeID()) return false;
    CFIndex left=CFDataGetLength(data);
    const UInt8 *p=CFDataGetBytePtr(data);
    bool found=false;
    while (left>0) {
        unsigned width=*p++;
        if (width>32) return false;
        CFIndex bytes=(width+7)/8;
        if (--left<bytes+4) return false;
        p+=bytes;
        if (!width) {
            if (found || !plr_unicast(p)) return false;
            found=true;
        }
        p+=4;
        left-=bytes+4;
    }
    return found;
}
static unsigned plr_need(const struct PlrNetworkState *s,int routes,bool offerGateway,bool offerDns) {
    if (s->configured!=1 || routes<0) return 0;
    // IPConfiguration may already have published Router while IPMonitor
    // has no primary and no route. plr_effective and plr_rank_default
    // must exclude competing routes, explicit policy and other services.
    if (s->primary!=1)
        return s->primary==0 && !routes && s->gateway>=0 && offerGateway ? 1u : 0u;
    // Scoped routes can be intentional. Never try to convert one to global.
    unsigned mask=(routes==0 && offerGateway && s->gateway>=0)?1u:0u;
    if (s->dns==0 && offerDns) mask|=2u;
    return mask;
}
static uint32_t plr_addr(int fd,const char *name) {
    struct ifreq req={0};
    strlcpy(req.ifr_name,name,sizeof req.ifr_name);
    if (ioctl(fd,SIOCGIFADDR,&req) || req.ifr_addr.sa_family!=AF_INET) return 0;
    struct sockaddr_in addr;
    memcpy(&addr,&req.ifr_addr,sizeof addr);
    return addr.sin_addr.s_addr;
}
// Check DHCP options from the current service, never infer them from a
// different interface or a default, and do not emit address information.
static unsigned plr_offer(void *sc,CFStringRef id,const struct PlrNetworkState *s,int routes) {
    CFDictionaryRef (*copy)(CFTypeRef,CFStringRef)=dlsym(sc,"SCDynamicStoreCopyDHCPInfo");
    CFDataRef (*option)(CFDictionaryRef,UInt8)=dlsym(sc,"DHCPInfoGetOptionData");
    CFDateRef (*expiry)(CFDictionaryRef)=dlsym(sc,"DHCPInfoGetLeaseExpirationTime");
    if (!copy || !option || !expiry) return 0;
    CFDictionaryRef info=copy(NULL,id);
    unsigned value=0;
    if (is_dict(info)) {
        if (plr_lease_status(info,expiry(info))==1) {
            CFDataRef routers=option(info,3);
            bool gateway=routers?plr_servers(routers):plr_classless_default(option(info,121));
            value=plr_need(s,routes,gateway,plr_servers(option(info,6)));
        }
    }
    if (info) CFRelease(info);
    return value;
}
static bool plr_effective(void *sc,CFStringRef id,CFStringRef device,uint32_t ip,bool primary) {
    CFPropertyListRef (*copy)(CFTypeRef,CFStringRef)=dlsym(sc,"SCDynamicStoreCopyValue");
    if (!copy) return false;
    CFDictionaryRef global=copy(NULL,CFSTR("State:/Network/Global/IPv4"));
    bool ok=false;
    if (!primary && !global) {
        int (*error)(void)=dlsym(sc,"SCError");
        if (!error || error()!=1004) return false;
        CFTypeRef v6=copy(NULL,CFSTR("State:/Network/Global/IPv6"));
        if (v6) { CFRelease(v6); return false; }
        if (error()!=1004 || station_routes(NULL)!=0) return false;
        ok=true;
    }
    if (primary && is_dict(global)) {
        CFTypeRef selected=CFDictionaryGetValue(global,CFSTR("PrimaryService"));
        CFTypeRef station=CFDictionaryGetValue(global,CFSTR("PrimaryInterface"));
        ok=selected && CFEqual(selected,id) && station && CFEqual(station,device);
    }
    if (global) CFRelease(global);
    if (!ok) return false;
    CFStringRef key=CFStringCreateWithFormat(NULL,NULL,CFSTR("State:/Network/Service/%@/IPv4"),id);
    if (!key) return false;
    CFDictionaryRef state=copy(NULL,key);
    CFRelease(key);
    ok=false;
    if (is_dict(state)) {
        CFArrayRef arr=CFDictionaryGetValue(state,CFSTR("Addresses"));
        if (arr && CFGetTypeID(arr)==CFArrayGetTypeID() && CFArrayGetCount(arr)==1) {
            CFStringRef str=CFArrayGetValueAtIndex(arr,0);
            char address[INET_ADDRSTRLEN];
            struct in_addr value;
            ok=str && CFGetTypeID(str)==CFStringGetTypeID() &&
               CFStringGetCString(str,address,sizeof address,kCFStringEncodingASCII) &&
               inet_pton(AF_INET,address,&value)==1 && value.s_addr==ip;
        }
    }
    if (state) CFRelease(state);
    return ok;
}
static int plr_refresh(void *sc,CFStringRef id,CFStringRef device,
                       const char *name,int fd,uint32_t addr,unsigned wanted) {
#define RESOLVE(ret,fn,args) ret (*fn)args=dlsym(sc,#fn); if (!fn) return ENOSYS
    RESOLVE(CFTypeRef,SCPreferencesCreate,(CFAllocatorRef,CFStringRef,CFStringRef));
    RESOLVE(Boolean,SCPreferencesLock,(CFTypeRef,Boolean));
    RESOLVE(Boolean,SCPreferencesUnlock,(CFTypeRef));
    RESOLVE(CFTypeRef,SCNetworkSetCopyCurrent,(CFTypeRef));
    RESOLVE(CFArrayRef,SCNetworkSetCopyServices,(CFTypeRef));
    RESOLVE(CFStringRef,SCNetworkServiceGetServiceID,(CFTypeRef));
    RESOLVE(Boolean,SCNetworkServiceGetEnabled,(CFTypeRef));
    RESOLVE(CFTypeRef,SCNetworkServiceGetInterface,(CFTypeRef));
    RESOLVE(CFStringRef,SCNetworkInterfaceGetBSDName,(CFTypeRef));
    RESOLVE(CFTypeRef,SCNetworkServiceCopyProtocol,(CFTypeRef,CFStringRef));
    RESOLVE(Boolean,SCNetworkProtocolGetEnabled,(CFTypeRef));
    RESOLVE(CFDictionaryRef,SCNetworkProtocolGetConfiguration,(CFTypeRef));
    RESOLVE(Boolean,SCNetworkInterfaceForceConfigurationRefresh,(CFTypeRef));
#undef RESOLVE
    CFTypeRef p=SCPreferencesCreate(NULL,CFSTR("PLR DHCP renewal"),NULL);
    if (!p) return EAGAIN;
    if (!SCPreferencesLock(p,false)) { CFRelease(p); return EBUSY; }
    CFTypeRef set=SCNetworkSetCopyCurrent(p);
    CFArrayRef services=set?SCNetworkSetCopyServices(set):NULL;
    int result=ENOENT;
    unsigned candidates=0;
    for (CFIndex i=0;services && i<CFArrayGetCount(services);i++) {
        CFTypeRef service=CFArrayGetValueAtIndex(services,i);
        if (!SCNetworkServiceGetEnabled(service)) continue;
        CFTypeRef iface=SCNetworkServiceGetInterface(service);
        CFStringRef bsd=iface?SCNetworkInterfaceGetBSDName(iface):NULL;
        if (bsd && CFEqual(bsd,device)) ++candidates;
    }
    for (CFIndex i=0;services && i<CFArrayGetCount(services);i++) {
        CFTypeRef service=CFArrayGetValueAtIndex(services,i);
        CFStringRef key=SCNetworkServiceGetServiceID(service);
        if (!key || !CFEqual(id,key) || !SCNetworkServiceGetEnabled(service)) continue;
        CFTypeRef iface=SCNetworkServiceGetInterface(service);
        CFStringRef bsd=iface?SCNetworkInterfaceGetBSDName(iface):NULL;
        if (!bsd || !CFEqual(bsd,device)) break;
        CFTypeRef proto=SCNetworkServiceCopyProtocol(service,CFSTR("IPv4"));
        CFTypeRef dns=SCNetworkServiceCopyProtocol(service,CFSTR("DNS"));
        CFDictionaryRef d=proto && SCNetworkProtocolGetEnabled(proto)?SCNetworkProtocolGetConfiguration(proto):NULL;
        CFTypeRef method=is_dict(d)?CFDictionaryGetValue(d,CFSTR("ConfigMethod")):NULL;
        CFDictionaryRef overrides=dns?SCNetworkProtocolGetConfiguration(dns):NULL;
        bool automatic=method && CFEqual(method,CFSTR("DHCP")) &&
            !CFDictionaryContainsKey(d,CFSTR("Router")) &&
            !CFDictionaryContainsKey(d,CFSTR("AdditionalRoutes")) &&
            !CFDictionaryContainsKey(d,CFSTR("ExcludedRoutes")) &&
            (!(wanted&2u) || (dns && SCNetworkProtocolGetEnabled(dns) &&
                (!overrides || (is_dict(overrides) && !CFDictionaryGetCount(overrides)))));
        if (proto) CFRelease(proto);
        if (dns) CFRelease(dns);
        result=EAGAIN;
        if (!automatic) break;
        char selected[IFNAMSIZ]={0}, ident[128];
        if (!CFStringGetCString(id,ident,sizeof ident,kCFStringEncodingUTF8)) break;
        struct PlrNetworkState state=station_state(name,ident);
        // The notification targets the entire interface, including IPv6.
        if (candidates!=1 ||
            plr_offer(sc,id,&state,station_routes(name))!=wanted ||
            !plr_effective(sc,id,device,addr,state.primary==1) ||
            station(fd,selected)!=1 ||
            strcmp(selected,name) || plr_addr(fd,name)!=addr) break;
        result=SCNetworkInterfaceForceConfigurationRefresh(iface)?0:EIO;
        break;
    }
    if (services) CFRelease(services);
    if (set) CFRelease(set);
    SCPreferencesUnlock(p);
    CFRelease(p);
    return result;
}
// A lock conflict or a changed preflight snapshot permits just one new
// observation series. A dispatched notification (even a failure) never does.
static int plr_setup_recovery(int configured, unsigned *missing, bool *checked,
                              bool *busyRetry, const char *name, const char *service) {
    if (!plr_missing_twice(configured,missing,checked)) return -1;
    const int rc=plr_reapply(name,service);
    if (rc==EBUSY && !*busyRetry) {
        *busyRetry=true;
        *checked=false;
        *missing=0;
    }
    return rc;
}
static void plr_check_lease(struct PlrRenew *r,const struct PlrNetworkState *s,int fd,
                            const char *name,const char *service,int lease,int routes) {
    void *sc=plr_configuration();
    if (!sc || lease!=1 || !service[0] || !plr_need(s,routes,true,true)) {
        plr_cancel(r,false); return;
    }
    CFStringRef id=CFStringCreateWithCString(NULL,service,kCFStringEncodingUTF8);
    CFStringRef dev=CFStringCreateWithCString(NULL,name,kCFStringEncodingASCII);
    const uint32_t addr=plr_addr(fd,name);
    uint64_t ms=clock_gettime_nsec_np(CLOCK_UPTIME_RAW)/1000000u;
    const unsigned issue=id && dev && addr && plr_effective(sc,id,dev,addr,s->primary==1)?plr_offer(sc,id,s,routes):0;
    if (plr_due(r,ms,addr,issue)) {
        int result=plr_refresh(sc,id,dev,name,fd,addr,issue);
        if ((result==EBUSY || result==EAGAIN || result==ENOENT) && !r->busyRetry) {
            plr_cancel(r,false);
            r->busyRetry=true;
            r->attempted=false;
            r->retryAfter=ms+5000;
        }
        char line[120];
        int n=snprintf(line,sizeof line,"PLR wlanrenew v1 ms=%llu issue=%u rc=%d\n",
                       (unsigned long long)ms,issue,result);
        int console=open("/dev/console",O_WRONLY|O_NOCTTY|O_NONBLOCK);
        if (console>=0) {
            if (n>0 && n<(int)sizeof line) (void)write(console,line,(size_t)n);
            close(console);
        }
    }
    if (dev) CFRelease(dev);
    if (id) CFRelease(id);
}
