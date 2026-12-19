// SPDX-License-Identifier: BSD-2-Clause-Patent
// Keep the pinned SystemConfiguration registration code. Find the interface
// selected by Ace6tWifiNet and report state transitions without identifiers.
#include "Ace6tWifiService.inc"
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

static int has_address(int fd, const char *name) {
    struct ifreq req = {0};
    strlcpy(req.ifr_name, name, sizeof req.ifr_name);
    if (ioctl(fd, SIOCGIFADDR, &req) || req.ifr_addr.sa_family != AF_INET) return 0;
    struct sockaddr_in addr;
    memcpy(&addr, &req.ifr_addr, sizeof(addr));
    unsigned ip = ntohl(addr.sin_addr.s_addr);
    return (ip >> 24) != 0 && (ip >> 24) != 127 && (ip >> 24) < 224 && (ip >> 16) != 0xa9fe;
}

// A service registration, an IPv4 address and a valid DHCP lease are three
// different events. Missing private API or unreported lease time is unknown.
static int has_lease(const char *service) {
    CFDictionaryRef (*copy)(CFTypeRef, CFStringRef) = dlsym(RTLD_DEFAULT,"SCDynamicStoreCopyDHCPInfo");
    CFDateRef (*expiration)(CFDictionaryRef) = dlsym(RTLD_DEFAULT,"DHCPInfoGetLeaseExpirationTime");
    if (!copy || !expiration || !service[0]) return -1;
    CFStringRef id = CFStringCreateWithCString(NULL, service, kCFStringEncodingUTF8);
    if (!id) return -1;
    CFDictionaryRef info = copy(NULL, id);
    CFRelease(id);
    if (!info) return -1;
    CFDateRef date = expiration(info);
    int active = date ? (CFDateGetAbsoluteTime(date) > CFAbsoluteTimeGetCurrent()) : -1;
    CFRelease(info);
    return active;
}

int main(void) {
    FILE *log = fopen("/private/var/log/ace6t-wifi-config.log", "a");
    if (!log) log = fopen("/dev/null", "w");
    if (!log) return 1;
    setvbuf(log, NULL, _IOLBF, 0);
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) { report(log, "none", errno, -1, -1, -1); fclose(log); return 1; }
    char configured[IFNAMSIZ] = {0}, service[128] = {0};
    int result = ENXIO, last = -1;
    unsigned retry = 0;
    for (unsigned t = 0; t < 900; ++t) {
        char name[IFNAMSIZ] = {0};
        int link = station(fd, name);
        if (link < 0) {
            if (!t || t == 30 || t == 120 || t == 899 || last >= 0)
                report(log, "none", ENXIO, -1, -1, -1);
            last = -1;
        } else {
            if (strcmp(name, configured)) {
                strlcpy(configured, name, sizeof configured);
                service[0] = 0;
                result = ENXIO;
                retry = 0;
                last = -1;
            }
            if (result && t >= retry) {
                CFStringRef device = CFStringCreateWithCString(NULL, name, kCFStringEncodingASCII);
                result = device ? configure_system_wifi(log, service, device) : ENOMEM;
                if (device) CFRelease(device);
                retry = t + (t < 60 ? 5 : 30);
            }
            const int address = has_address(fd, name);
            const int lease = link && address && !result ? has_lease(service) : -1;
            const int state = (link << 4) | (address << 3) | ((lease+1) << 1) | !!result;
            if (last != state) report(log, name, result, link, address, lease);
            last = state;
            if (link && address && !result && lease == 1) break;
        }
        sleep(1);
    }
    close(fd);
    fclose(log);
    return result ? 1 : 0;
}
