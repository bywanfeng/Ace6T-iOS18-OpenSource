// SPDX-License-Identifier: BSD-2-Clause-Patent
// Keep the pinned SystemConfiguration registration code. Find the interface
// selected by Ace6tWifiNet and report state transitions without identifiers.
#include "Ace6tWifiService.inc"
#include "PlrStationService.h"
#include <arpa/inet.h>
#include <fcntl.h>
#include <time.h>

// From 22G100 bsd/net/if_media.h. SIOCGIFMEDIA is served by Ace6tWifiNet.
enum { PlrMediaTypeMask = 0xe0, Plr80211 = 0x80, PlrMediaActive = 2 };

static void report(FILE *log, const char *name, int result, int link, int ip, int lease) {
    char buf[256];
    int n = snprintf(buf, sizeof buf,
            "FXLOG %lld.000 ace6t-wifi-dhcp[%d] station=%s config=%d link=%d ipv4=%d lease=%d\n",
            (long long)time(NULL), getpid(), name, result, link, ip, lease);
    if (n <= 0 || n >= (int)sizeof buf) return;
    if (log) fputs(buf, log);
    int console = open("/dev/console", O_WRONLY | O_NOCTTY | O_NONBLOCK);
    if (console >= 0) {
        (void)write(console, buf, (size_t)n);
        close(console);
    }
}

static int station(int fd, char name[IFNAMSIZ]) {
    struct if_nameindex *interfaces = if_nameindex();
    if (!interfaces) return -1;
    int result = -1;
    for (struct if_nameindex *p = interfaces; p->if_index && p->if_name; ++p) {
        if (strncmp(p->if_name, "en", 2) || !p->if_name[2] ||
            strspn(p->if_name + 2, "0123456789") != strlen(p->if_name + 2)) continue;
        struct ifmediareq media = {0};
        strlcpy(media.ifm_name, p->if_name, sizeof media.ifm_name);
        if (ioctl(fd, SIOCGIFMEDIA, &media) ||
            (media.ifm_current & PlrMediaTypeMask) != Plr80211) continue;
        struct ifreq req = {0};
        strlcpy(req.ifr_name, p->if_name, sizeof req.ifr_name);
        if (ioctl(fd, SIOCGIFFLAGS, &req) || !(req.ifr_flags & IFF_UP)) continue;
        strlcpy(name, p->if_name, IFNAMSIZ);
        result = !!(media.ifm_status & PlrMediaActive);
        break;
    }
    if_freenameindex(interfaces);
    return result;
}

static uint32_t station_address(int fd, const char *name) {
    struct ifreq req = {0};
    strlcpy(req.ifr_name, name, sizeof req.ifr_name);
    if (ioctl(fd, SIOCGIFADDR, &req) || req.ifr_addr.sa_family != AF_INET) return 0;
    struct sockaddr_in addr;
    memcpy(&addr, &req.ifr_addr, sizeof(addr));
    unsigned ip = ntohl(addr.sin_addr.s_addr);
    if (!(ip >> 24) || (ip >> 24)==127 || (ip >> 24)>=224 || (ip >> 16)==0xa9fe) return 0;
    return addr.sin_addr.s_addr;
}

// Used only by the serialized station loop. Resolve symbols through the
// acquired handle even when another client opened the framework RTLD_LOCAL.
static void *plr_configuration(void) {
    static void *sc;
    if (!sc) sc = dlopen("/System/Library/Frameworks/SystemConfiguration.framework/SystemConfiguration",
                         RTLD_LAZY | RTLD_LOCAL);
    return sc;
}

// SCNetworkSet and service membership can change without an IFM_ACTIVE
// transition or a new BSD name. Re-read the selected binding at each probe.
// This path is strictly read-only, including when the service disappears.
struct PlrBinding {
    char service[128], location[128];
    bool dhcp;
};
static int plr_selection(const char *name, struct PlrBinding *out) {
    void *sc=plr_configuration();
    if (!sc) return ENOSYS;
#define BIND(ret,fn,args) ret (*fn)args=dlsym(sc,#fn); if (!fn) return ENOSYS
    BIND(CFTypeRef,SCPreferencesCreate,(CFAllocatorRef,CFStringRef,CFStringRef));
    BIND(Boolean,SCPreferencesLock,(CFTypeRef,Boolean));
    BIND(Boolean,SCPreferencesUnlock,(CFTypeRef));
    BIND(CFPropertyListRef,SCPreferencesGetValue,(CFTypeRef,CFStringRef));
    BIND(CFTypeRef,SCNetworkSetCopyCurrent,(CFTypeRef));
    BIND(CFStringRef,SCNetworkSetGetSetID,(CFTypeRef));
    BIND(CFArrayRef,SCNetworkSetCopyServices,(CFTypeRef));
    BIND(CFStringRef,SCNetworkServiceGetServiceID,(CFTypeRef));
    BIND(Boolean,SCNetworkServiceGetEnabled,(CFTypeRef));
    BIND(CFArrayRef,SCNetworkSetGetServiceOrder,(CFTypeRef));
#undef BIND
    const struct PlrSelect fn={SCNetworkSetCopyCurrent,SCNetworkSetCopyServices,
        SCNetworkServiceGetServiceID,SCNetworkServiceGetEnabled,SCNetworkSetGetServiceOrder};
    CFTypeRef prefs=SCPreferencesCreate(NULL,CFSTR("PLR Wi-Fi selection"),NULL);
    if (!prefs) return EIO;
    if (!SCPreferencesLock(prefs,false)) { CFRelease(prefs); return EBUSY; }
    CFStringRef device=CFStringCreateWithCString(NULL,name,kCFStringEncodingASCII);
    CFDictionaryRef all=SCPreferencesGetValue(prefs,CFSTR("NetworkServices"));
    CFStringRef service=NULL;
    int rc=plr_choose(&fn,prefs,all,device,&service);
    if (!rc && !service) rc=ENOENT;
    if (!rc) {
        CFTypeRef set=SCNetworkSetCopyCurrent(prefs);
        CFStringRef location=set?SCNetworkSetGetSetID(set):NULL;
        if (!plr_string(location) ||
            !CFStringGetCString(service,out->service,sizeof out->service,kCFStringEncodingUTF8) ||
            !CFStringGetCString(location,out->location,sizeof out->location,kCFStringEncodingUTF8))
            rc=EINVAL;
        if (set) CFRelease(set);
        CFDictionaryRef entry=CFDictionaryGetValue(all,service);
        CFDictionaryRef ip=CFDictionaryGetValue(entry,CFSTR("IPv4"));
        CFTypeRef method=plr_dict(ip)?CFDictionaryGetValue(ip,CFSTR("ConfigMethod")):NULL;
        out->dhcp=method && CFEqual(method,CFSTR("DHCP")) &&
            !CFDictionaryContainsKey(ip,CFSTR("__INACTIVE__")) &&
            !CFDictionaryContainsKey(ip,CFSTR("Router")) &&
            !CFDictionaryContainsKey(ip,CFSTR("AdditionalRoutes")) &&
            !CFDictionaryContainsKey(ip,CFSTR("ExcludedRoutes")) &&
            !CFDictionaryContainsKey(entry,CFSTR("PrimaryRank"));
    }
    if (service) CFRelease(service);
    if (device) CFRelease(device);
    SCPreferencesUnlock(prefs);
    CFRelease(prefs);
    return rc;
}

// Re-notify configd of its *existing* preferences only. No SetValue,
// AddService, change of current set, CommitChanges, route or DNS override.
// Require the same active service ID, BSD interface and enabled membership.
// Setup must have been explicitly missing on two consecutive reads.
static int plr_reapply(const char *name, const char *service) {
    void *sc = plr_configuration();
    if (!sc || !name[0] || !service[0]) return ENOSYS;
#define PLR_SC(ret, fn, args) ret (*fn)args = dlsym(sc, #fn); if (!fn) return ENOSYS
    PLR_SC(CFTypeRef, SCPreferencesCreate, (CFAllocatorRef, CFStringRef, CFStringRef));
    PLR_SC(Boolean, SCPreferencesLock, (CFTypeRef, Boolean));
    PLR_SC(Boolean, SCPreferencesUnlock, (CFTypeRef));
    PLR_SC(Boolean, SCPreferencesApplyChanges, (CFTypeRef));
    PLR_SC(CFTypeRef, SCNetworkSetCopyCurrent, (CFTypeRef));
    PLR_SC(CFArrayRef, SCNetworkSetCopyServices, (CFTypeRef));
    PLR_SC(CFStringRef, SCNetworkServiceGetServiceID, (CFTypeRef));
    PLR_SC(Boolean, SCNetworkServiceGetEnabled, (CFTypeRef));
    PLR_SC(CFTypeRef, SCNetworkServiceGetInterface, (CFTypeRef));
    PLR_SC(CFStringRef, SCNetworkInterfaceGetBSDName, (CFTypeRef));
#undef PLR_SC
    CFTypeRef prefs = SCPreferencesCreate(NULL, CFSTR("PLR Wi-Fi refresh"), NULL);
    if (!prefs) return EIO;
    if (!SCPreferencesLock(prefs, false)) { CFRelease(prefs); return EBUSY; }
    int status = ENOENT;
    CFTypeRef set = SCNetworkSetCopyCurrent(prefs);
    CFArrayRef members = set ? SCNetworkSetCopyServices(set) : NULL;
    CFStringRef id = CFStringCreateWithCString(NULL, service, kCFStringEncodingUTF8);
    CFStringRef station = CFStringCreateWithCString(NULL, name, kCFStringEncodingASCII);
    if (members && id && station) {
        for (CFIndex i = 0; i < CFArrayGetCount(members); ++i) {
            CFTypeRef item = CFArrayGetValueAtIndex(members, i);
            CFStringRef current = SCNetworkServiceGetServiceID(item);
            if (!current || !CFEqual(id, current) || !SCNetworkServiceGetEnabled(item)) continue;
            CFTypeRef iface = SCNetworkServiceGetInterface(item);
            CFStringRef device = iface ? SCNetworkInterfaceGetBSDName(iface) : NULL;
            if (!device || !CFEqual(station, device)) continue;
            status = SCPreferencesApplyChanges(prefs) ? 0 : EIO;
            break;
        }
    }
    if (station) CFRelease(station);
    if (id) CFRelease(id);
    if (members) CFRelease(members);
    if (set) CFRelease(set);
    SCPreferencesUnlock(prefs);
    CFRelease(prefs);
    return status;
}

static bool plr_missing_twice(int setup, unsigned *missing, bool *tried) {
    if (*tried) return false;
    if (setup != 0) { *missing = 0; return false; }
    if (++*missing < 2) return false;
    *tried = true;
    return true;
}

// A service registration, an IPv4 address and a valid DHCP lease are three
// different events. Apple's infinite lease has a start but no expiration.
static int has_lease(const char *service) {
    void *sc = plr_configuration();
    if (!sc) return -1;
    CFDictionaryRef (*copy)(CFTypeRef, CFStringRef) = dlsym(sc,"SCDynamicStoreCopyDHCPInfo");
    CFDateRef (*expiration)(CFDictionaryRef) = dlsym(sc,"DHCPInfoGetLeaseExpirationTime");
    if (!copy || !expiration || !service[0]) return -1;
    CFStringRef id = CFStringCreateWithCString(NULL, service, kCFStringEncodingUTF8);
    if (!id) return -1;
    CFDictionaryRef info = copy(NULL, id);
    CFRelease(id);
    if (!info) return -1;
    int active = plr_dict(info) ? plr_lease_status(info,expiration(info)) : -1;
    CFRelease(info);
    return active;
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
// 22G100 configd publishes a dictionary of CFAbsoluteTime numbers via
// kSCDynamicStoreDomainPlugin + "InterfaceNamer". The State: spelling is
// monitored independently. No service IDs, names or dictionary contents leave.
#include <SystemConfiguration/SCDynamicStore.h>
#include <dispatch/dispatch.h>
#include <math.h>
#include <stdint.h>

enum PlrNamerState {
    PlrNamerNoAPI, PlrNamerNoSession, PlrNamerNoKey, PlrNamerOther,
    PlrNamerMalformed, PlrNamerDictionary, PlrNamerDenied
};
struct PlrNamerResult {
    unsigned state, marks;
    uint32_t ms[3]; // quiet / complete / timeout relative to START
};
static struct PlrNamerResult plr_namer_missing(unsigned state) {
    return (struct PlrNamerResult){state, 0, {UINT32_MAX, UINT32_MAX, UINT32_MAX}};
}

static struct PlrNamerResult plr_namer_decode(CFTypeRef value, int error) {
    if (!value) {
        // kSCStatusNoKey, kSCStatusAccessError
        return plr_namer_missing(error == 1004 ? PlrNamerNoKey :
                                 error == 1003 ? PlrNamerDenied : PlrNamerOther);
    }
    if (CFGetTypeID(value) != CFDictionaryGetTypeID()) return plr_namer_missing(PlrNamerMalformed);
    struct PlrNamerResult out = plr_namer_missing(PlrNamerDictionary);
    CFStringRef keys[] = {CFSTR("*QUIET*"), CFSTR("*COMPLETE*"), CFSTR("*TIMEOUT*"),
        CFSTR("*QUIET&NAMED*"), CFSTR("*TIMEOUT&NAMED*"), CFSTR("*STACK*"),
        CFSTR("*START*"), CFSTR("*UPGRADED*")};
    double times[8] = {0};
    for (unsigned i = 0; i < 8; ++i) {
        CFTypeRef mark = CFDictionaryGetValue(value, keys[i]);
        if (!mark) continue;
        if (CFGetTypeID(mark) != CFNumberGetTypeID() ||
            !CFNumberGetValue(mark, kCFNumberDoubleType, &times[i]) ||
            !isfinite(times[i]) || times[i] <= 0) {
            out.state = PlrNamerMalformed;
            continue;
        }
        out.marks |= 1u << i;
    }
    if (out.marks & 64u) {
        for (unsigned i = 0; i < 3; ++i) {
            if (!(out.marks & (1u << i))) continue;
            const double span = (times[i] - times[6]) * 1000.0;
            if (isfinite(span) && span >= 0 && span < (double)UINT32_MAX - 0.5)
                out.ms[i] = (uint32_t)(span + 0.5);
        }
    }
    return out;
}

struct PlrNamerAPI {
    SCDynamicStoreRef (*create)(CFAllocatorRef, CFStringRef, SCDynamicStoreCallBack, SCDynamicStoreContext *);
    CFPropertyListRef (*copy)(SCDynamicStoreRef, CFStringRef);
    int (*error)(void);
};
static void plr_namer_read(const struct PlrNamerAPI *api, struct PlrNamerResult out[2]) {
    out[0] = out[1] = plr_namer_missing(PlrNamerNoAPI);
    if (!api->create || !api->copy || !api->error) return;
    SCDynamicStoreRef store = api->create(NULL, CFSTR("PLR Wi-Fi observer"), NULL, NULL);
    if (!store) {
        out[0] = out[1] = plr_namer_missing(api->error() == 1003 ? PlrNamerDenied : PlrNamerNoSession);
        return;
    }
    CFStringRef keys[2] = {CFSTR("Plugin:InterfaceNamer"), CFSTR("State:/Plugin/InterfaceNamer")};
    for (unsigned i = 0; i < 2; ++i) {
        CFPropertyListRef value = api->copy(store, keys[i]);
        out[i] = plr_namer_decode(value, value ? 0 : api->error());
        if (value) CFRelease(value);
    }
    CFRelease(store);
}

static int plr_namer_format(char *buf, size_t size, uint64_t ms, unsigned n, const struct PlrNamerResult out[2]) {
    int length = snprintf(buf, size, "PLR ifname v1 ms=%llu n=%u state=%u marks=%u alias=%u alt=%u "
        "quiet=%u complete=%u timeout=%u\n", (unsigned long long)ms, n, out[0].state,
        out[0].marks, out[1].state, out[1].marks, out[0].ms[0], out[0].ms[1], out[0].ms[2]);
    return length > 0 && (size_t)length < size ? length : 0;
}

// One outstanding read at most. The helper's station loop never waits for it
// and can exit normally at any point. No FILE shared with the main thread.
static void plr_namer_step(void *context) {
    static const unsigned waits[] = {1,1,2,2,4,5,5,10,15,15,30,30,60,120,300};
    unsigned n = (unsigned)(uintptr_t)context;
    void *sc = dlopen("/System/Library/Frameworks/SystemConfiguration.framework/SystemConfiguration",
                      RTLD_LAZY | RTLD_LOCAL);
    struct PlrNamerAPI api = {0};
    if (sc) {
        api.create = dlsym(sc, "SCDynamicStoreCreate");
        api.copy = dlsym(sc, "SCDynamicStoreCopyValue");
        api.error = dlsym(sc, "SCError");
    }
    struct PlrNamerResult out[2];
    plr_namer_read(&api, out);
    if (sc) dlclose(sc);
    char line[192];
    int count = plr_namer_format(line, sizeof line, clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000u, n, out);
    if (count) {
        int fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_NONBLOCK);
        if (fd >= 0) {
            (void)write(fd, line, (size_t)count);
            close(fd);
        }
    }
    if (n < sizeof waits / sizeof waits[0])
        dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, (int64_t)waits[n] * NSEC_PER_SEC),
            dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_LOW, 0), (void *)(uintptr_t)(n + 1u), plr_namer_step);
}

// D74AP 22G100 bsd/net/route.h's public rt_msghdr v5 wire fields.
// The iOS SDK does not ship net/route.h. Parse actual NET_RT_DUMP records,
// including compact zero-length masks. This is read-only, never RTM_ADD.
#include <sys/sysctl.h>
struct PlrRoute {
    uint16_t size;
    uint8_t version, type;
    uint16_t index, pad;
    uint32_t flags, addrs;
    uint32_t words[5 + 14]; // pid/seq/errno/use/inits + rt_metrics
};
_Static_assert(sizeof(struct PlrRoute) == 92, "22G100 route ABI");

static int route_flags(const uint8_t *p, size_t n, unsigned index) {
    if (!index) return -1;
    int found = 0;
    while (n) {
        struct PlrRoute h;
        if (n < sizeof h) return -1;
        memcpy(&h, p, sizeof h);
        if (h.version != 5 || h.size < sizeof h || h.size > n) return -1;
        // A missing global service is insufficient evidence of a missing
        // route. In the all-interface check reject any active default,
        // including direct, scoped, policy reject and split /1 entries.
        // This is deliberately conservative for more-specific 0/128 prefixes.
        if (index==UINT32_MAX && (h.flags & 1)) {
            if (!(h.addrs&1) || h.size<sizeof h+8) return -1;
            const uint8_t *dst=p+sizeof h;
            if (dst[0]<8 || dst[0]>h.size-sizeof h || dst[1]!=AF_INET) return -1;
            if (!(dst[4]&0x7f) && !dst[5] && !dst[6] && !dst[7]) return 1;
        }
        if (h.index == index && (h.flags & (1|4|8|0x1000)) == 1 && (h.addrs & 7) == 7) {
            size_t at = sizeof h;
            bool is_default = true;
            for (unsigned i = 0; i < 3; ++i) {
                if (h.size - at < 4) return -1;
                const uint8_t *s = p + at;
                const size_t step = s[0] ? (s[0] + 3u) & ~3u : 4;
                if (step > h.size - at) return -1;
                if (i == 2) {
                    for (unsigned k = 4; k < s[0] && k < 8; ++k)
                        if (s[k]) is_default = false;
                } else if (i == 1 && !(h.flags & 2)) {
                    // IPMonitor uses an AF_LINK gateway without RTF_GATEWAY
                    // for a directly connected default (proxy ARP).
                    if (s[0] < 8 || s[1] != AF_LINK) {
                        is_default = false;
                    } else {
                        uint16_t link_index;
                        memcpy(&link_index, s + 2, sizeof link_index);
                        if (link_index != index || 8u + s[5] + s[6] + s[7] > s[0])
                            is_default = false;
                    }
                } else if (s[0] < 8 || s[1] != AF_INET) {
                    is_default = false;
                } else {
                    uint32_t addr;
                    memcpy(&addr, s + 4, sizeof addr);
                    if (i ? !addr : !!addr) is_default = false;
                }
                at += step;
            }
            if (is_default) found |= (h.flags & 0x1000000) ? 2 : 1;
        }
        p += h.size;
        n -= h.size;
    }
    return found;
}

static int station_routes(const char *name) {
    int mib[] = {CTL_NET, PF_ROUTE, 0, AF_INET, NET_RT_DUMP, 0};
    size_t n = 0;
    if (sysctl(mib, 6, NULL, &n, NULL, 0) || !n || n > 1024 * 1024) return -1;
    uint8_t *data = malloc(n);
    if (!data) return -1;
    int flags = sysctl(mib, 6, data, &n, NULL, 0) ? -1 :
        route_flags(data, n, name ? if_nametoindex(name) : UINT32_MAX);
    free(data);
    return flags;
}

struct PlrNetworkState {
    int primary, gateway, dns, configured;
    int observedPrimary; // route log reports the observation independently of recovery policy
};
static bool is_dict(CFTypeRef x) {
    return x && CFGetTypeID(x) == CFDictionaryGetTypeID();
}
// Match IPMonitor's setup and state service-level dictionaries. A rank
// assertion can intentionally keep the service from becoming primary.
static bool plr_rank_default(void *sc,CFStringRef id) {
    CFPropertyListRef (*copy)(CFTypeRef,CFStringRef)=dlsym(sc,"SCDynamicStoreCopyValue");
    int (*error)(void)=dlsym(sc,"SCError");
    if (!copy || !error) return false;
    for (unsigned i=0;i<2;++i) {
        CFStringRef key=CFStringCreateWithFormat(NULL,NULL,CFSTR("%@:/Network/Service/%@"),
                                                  i?CFSTR("State"):CFSTR("Setup"),id);
        if (!key) return false;
        CFDictionaryRef entity=copy(NULL,key);
        bool clear=entity ? (is_dict(entity) && !CFDictionaryContainsKey(entity,CFSTR("PrimaryRank")))
                          : (i==1 && error()==1004);
        if (entity) CFRelease(entity);
        CFRelease(key);
        if (!clear) return false;
    }
    return true;
}
static struct PlrNetworkState station_state(const char *name, const char *service) {
    struct PlrNetworkState state = {-1,-1,-1,-1,-1};
    void *sc = plr_configuration();
    if (!sc) return state;
    struct PlrNamerAPI api = {
        dlsym(sc, "SCDynamicStoreCreate"), dlsym(sc, "SCDynamicStoreCopyValue"),
        dlsym(sc, "SCError")
    };
    if (!api.create || !api.copy || !api.error || !service[0]) return state;
    SCDynamicStoreRef store = api.create(NULL, CFSTR("PLR Wi-Fi route"), NULL, NULL);
    if (!store) return state;
    CFStringRef station = CFStringCreateWithCString(NULL, name, kCFStringEncodingASCII);
    if (station) {
        CFDictionaryRef global = api.copy(store, CFSTR("State:/Network/Global/IPv4"));
        if (!global && api.error()==1004) state.primary=0;
        if (is_dict(global)) {
            CFTypeRef v = CFDictionaryGetValue(global, CFSTR("PrimaryInterface"));
            state.primary = v && CFEqual(v, station);
        }
        if (global) CFRelease(global);
        CFStringRef key = CFStringCreateWithFormat(NULL, NULL,
            CFSTR("Setup:/Network/Service/%s/Interface"), service);
        if (key) {
            CFDictionaryRef config = api.copy(store, key);
            if (!config && api.error() == 1004) state.configured = 0;
            if (is_dict(config)) {
                CFTypeRef v = CFDictionaryGetValue(config, CFSTR("DeviceName"));
                if (v && CFEqual(v, station)) state.configured = 1;
            }
            if (config) CFRelease(config);
            CFRelease(key);
        }
        // Interface may have been published before the IPv4 entity. A
        // matching interface alone does not tell IPConfiguration to run DHCP.
        if (state.configured==1) {
            key=CFStringCreateWithFormat(NULL,NULL,
                CFSTR("Setup:/Network/Service/%s/IPv4"),service);
            CFDictionaryRef ip=key?api.copy(store,key):NULL;
            if (!ip) state.configured=key && api.error()==1004 ? 0 : -1;
            else {
                CFTypeRef method=is_dict(ip)?CFDictionaryGetValue(ip,CFSTR("ConfigMethod")):NULL;
                if (!plr_string(method) || !CFEqual(method,CFSTR("DHCP"))) state.configured=-1;
                CFRelease(ip);
            }
            if (key) CFRelease(key);
        }
        CFRelease(station);
    }
    for (int i = 0; i <= 1; ++i) {
        CFStringRef key = CFStringCreateWithFormat(NULL, NULL,
            CFSTR("State:/Network/Service/%s/%@"), service, i ? CFSTR("DNS") : CFSTR("IPv4"));
        if (!key) continue;
        CFDictionaryRef d = api.copy(store, key);
        if (!d && i && api.error()==1004) state.dns=0;
        if (is_dict(d)) {
            if (i) {
                CFTypeRef v = CFDictionaryGetValue(d, CFSTR("ServerAddresses"));
                state.dns = v && CFGetTypeID(v) == CFArrayGetTypeID() && CFArrayGetCount(v);
            } else {
                CFTypeRef v = CFDictionaryGetValue(d, CFSTR("Router"));
                state.gateway = v && CFGetTypeID(v) == CFStringGetTypeID() && CFStringGetLength(v);
            }
        }
        if (d) CFRelease(d);
        CFRelease(key);
    }
    // Keep an explicit scope or unreadable rank out of the no-primary
    // recovery path, even if Router itself was not published. Re-evaluated
    // under the preferences lock immediately before the refresh request.
    state.observedPrimary=state.primary;
    if (state.primary==0 && state.gateway>=0) {
        CFStringRef id=CFStringCreateWithCString(NULL,service,kCFStringEncodingUTF8);
        if (!id || !plr_rank_default(sc,id)) state.primary=-1;
        if (id) CFRelease(id);
    }
    CFRelease(store);
    return state;
}

static void network_report(int routes, const struct PlrNetworkState *s, int apply) {
    char line[192];
    int n = snprintf(line, sizeof line,
        "PLR wlanroute v1 ms=%llu setup=%d primary=%d router=%d dns=%d route=%d apply=%d\n",
        (unsigned long long)clock_gettime_nsec_np(CLOCK_UPTIME_RAW)/1000000u,
        s->configured, s->observedPrimary, s->gateway, s->dns, routes, apply);
    int fd = open("/dev/console", O_WRONLY | O_NONBLOCK | O_NOCTTY);
    if (fd >= 0) {
        if (n > 0 && n < (int)sizeof line) (void)write(fd, line, (size_t)n);
        close(fd);
    }
}

#include "PlrStationRenew.h"

int main(void) {
    struct PlrRenew renewal={0};
    struct PlrBinding binding={0};
    uint32_t lastAddress=0;
    dispatch_async_f(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_LOW, 0), NULL, plr_namer_step);
    FILE *log = fopen("/private/var/log/ace6t-wifi-config.log", "a");
    if (!log) log = fopen("/dev/null", "w");
    if (!log) return 1;
    setvbuf(log, NULL, _IOLBF, 0);
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) { report(log, "none", errno, -1, -1, -1); fclose(log); return 1; }
    char configured[IFNAMSIZ] = {0}, service[128] = {0};
    int result = ENXIO, last = -1, selection=0;
    unsigned retry = 0;
    unsigned probe = 0, missing = 0;
    int lease = -1;
    bool checked = false, setupBusyRetry = false;
    for (unsigned t = 0;; ++t) {
        char name[IFNAMSIZ] = {0};
        int link = station(fd, name);
        if (link<=0 || strcmp(name,configured)) {
            plr_cancel(&renewal,true);
            setupBusyRetry=false;
            binding=(struct PlrBinding){0};
            lastAddress=0;
            selection=0;
        }
        if (link < 0) {
            if (!t || t == 30 || t == 120 || t == 899 || last >= 0)
                report(log, "none", ENXIO, -1, -1, -1);
            last = -1;
            checked = false;
            probe = missing = 0;
            lease = -1;
        } else {
            if (strcmp(name, configured)) {
                strlcpy(configured, name, sizeof configured);
                service[0] = 0;
                result = ENXIO;
                retry = 0;
                probe = missing = 0;
                lease = -1;
                checked = false;
                last = -1;
            }
            // A user may have changed the active configuration while down.
            if (link && (last<0 || !(last & 16))) {
                result=ENXIO;
                retry=probe=missing=0;
                checked=false;
                service[0]=0;
            }
            if (result && t >= retry) {
                CFStringRef device = CFStringCreateWithCString(NULL, name, kCFStringEncodingASCII);
                result = device ? configure_system_wifi(log, service, device) : ENOMEM;
                if (device) CFRelease(device);
                retry = t + (t < 60 ? 5 : 30);
            }
            const uint32_t ip=station_address(fd,name);
            const int address=!!ip;
            if (ip!=lastAddress) {
                lastAddress=ip;
                probe=missing=0;
                plr_cancel(&renewal,false);
            }
            bool inspect=link && !result && (!probe || t>=probe);
            if (inspect) {
                struct PlrBinding active={0};
                selection=plr_selection(name,&active);
                if (selection) {
                    // A failed lookup invalidates this sample, never the
                    // original registration or the per-link action budget.
                    probe=t+5;
                    missing=0;
                    inspect=false;
                } else {
                    if (strcmp(active.service,binding.service) ||
                        strcmp(active.location,binding.location) || active.dhcp!=binding.dhcp) {
                        plr_cancel(&renewal,false);
                        missing=0;
                    }
                    binding=active;
                    strlcpy(service,binding.service,sizeof service);
                }
            }
            if (!link || !address || result || selection) {
                lease=-1;
                plr_cancel(&renewal,false);
            }
            else if (inspect) lease = has_lease(service);
            const int state = (link << 4) | (address << 3) | ((lease+1) << 1) | !!(result || selection);
            if (last != state) report(log, name, result?result:selection, link, address, lease);
            last = state;
            if (!link) {
                probe = missing = 0;
                checked = false;
            } else if (inspect) {
                const struct PlrNetworkState state = station_state(name, service);
                const int apply = plr_setup_recovery(binding.dhcp?state.configured:-1,&missing,&checked,
                                                     &setupBusyRetry,name,service);
                int routes=station_routes(name);
                network_report(routes, &state, apply);
                plr_check_lease(&renewal,&state,fd,name,service,binding.dhcp?lease:-1,routes);
                probe = t + (address && state.primary == 1 && state.dns == 1 &&
                             state.configured == 1 && routes>0 ? 30 : 5);
            }
        }
        sleep(1);
    }
    close(fd);
    fclose(log);
    return result ? 1 : 0;
}
