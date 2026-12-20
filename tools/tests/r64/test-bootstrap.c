// SPDX-License-Identifier: BSD-2-Clause-Patent
// CoreFoundation in RAM, mocked service store only. No live SC sessions.
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <stdbool.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "PlrStationService.h"
static int locked, fail, applied, lastError;
static CFMutableDictionaryRef settings;
static CFStringRef member;
static unsigned reads;
enum Store { Missing, Visible, Mismatch, Denied, BadShape };
static enum Store setup;
static CFMutableDictionaryRef dict(void){
    return CFDictionaryCreateMutable(NULL,0,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks);
}
static Boolean apply(CFTypeRef p){assert(p==settings&&locked);++applied;return !fail;}
static int scerror(void){return lastError;}
static CFPropertyListRef copySetup(CFTypeRef session,CFStringRef key) {
    assert(!session&&locked&&key);
    CFStringRef expected=CFStringCreateWithFormat(NULL,NULL,CFSTR("Setup:/Network/Service/%@/Interface"),member);
    assert(CFEqual(key,expected));
    CFRelease(expected);
    ++reads;
    if (setup==Denied || setup==Missing) {
        lastError=setup==Denied?1003:1004;
        return NULL;
    }
    if (setup==BadShape) return CFRetain(CFSTR("bad"));
    CFMutableDictionaryRef value=dict();
    CFDictionarySetValue(value,CFSTR("DeviceName"),setup==Visible?CFSTR("en4"):CFSTR("en3"));
    return value;
}
static void testPending(void) {
    struct PlrPendingApply p={0};
    const struct PlrApplyAPI api={copySetup,scerror,apply};
    settings=dict();
    member=CFSTR("test");
    CFStringRef setID=CFSTR("set"),device=CFSTR("en4");
    CFMutableDictionaryRef all=dict(),entry=dict(),iface=dict();
    CFDictionarySetValue(iface,CFSTR("DeviceName"),device);
    CFDictionarySetValue(entry,CFSTR("Interface"),iface);
    CFDictionarySetValue(all,member,entry);
    locked=1;
#define KEEP() plr_remember_apply(&p,member,setID,all,device)
#define CHECK() plr_finish_apply(&p,&api,settings,member,setID,all,device)
    KEEP();setup=Missing;
    assert(CHECK()==EAGAIN&&!applied);
    // Mutation of a nested dictionary must invalidate the immutable snapshot.
    CFDictionarySetValue(iface,CFSTR("Hardware"),CFSTR("AirPort"));
    assert(!CHECK()&&!p.serviceID&&!applied);
    KEEP();assert(CHECK()==EAGAIN);assert(!CHECK() && applied==1);
    assert(!CHECK()&&applied==1);
    KEEP();assert(CHECK()==EAGAIN);setup=Denied;
    assert(CHECK()==EIO);setup=Missing;assert(CHECK()==EIO&&applied==1);
    setup=Visible;assert(!CHECK()&&!p.serviceID);
    KEEP();setup=Missing;fail=1;
    assert(CHECK()==EAGAIN&&CHECK()==EIO&&applied==2);
    fail=0;assert(CHECK()==EIO&&applied==2);
    plr_forget_apply(&p);
    CFRelease(settings);CFRelease(all);CFRelease(entry);CFRelease(iface);
    locked=0;
    puts("PASS immutable service snapshot, two explicit misses, notification budget and unknown state");
#undef KEEP
#undef CHECK
}

#ifdef PLR_LOCAL
static int added,sets,commitFails,committed,disabled;
static CFStringRef setID;
static CFTypeRef prefs(CFAllocatorRef a, CFStringRef b, CFStringRef c) {
    assert(!a && b && !c);return CFRetain(settings);
}
static Boolean lock(CFTypeRef p, Boolean wait){assert(p && !wait && !locked);locked=1;return true;}
static Boolean unlock(CFTypeRef p){assert(p&&locked);locked=0;return true;}
static Boolean commit(CFTypeRef p){assert(p&&locked);++committed;return !commitFails;}
static CFPropertyListRef get(CFTypeRef p,CFStringRef k){assert(p&&locked);lastError=1004;return CFDictionaryGetValue(settings,k);}
static Boolean put(CFTypeRef p,CFStringRef k,CFPropertyListRef v){assert(p&&locked);CFDictionarySetValue(settings,k,v);return true;}
static CFTypeRef serviceCopy(CFTypeRef p,CFStringRef k){assert(p&&locked);return CFRetain(k);}
static CFTypeRef current(CFTypeRef p){assert(p&&locked);return sets?CFRetain(p):NULL;}
static CFTypeRef create(CFTypeRef p){assert(p&&locked);return CFRetain(p);}
static Boolean selectSet(CFTypeRef p){assert(p&&locked);++sets;return true;}
static CFStringRef selectedSet(CFTypeRef p){assert(p&&locked);return setID;}
static CFArrayRef members(CFTypeRef p){assert(p&&locked);const void *v[]={member};return CFArrayCreate(NULL,v,member?1:0,&kCFTypeArrayCallBacks);}
static CFArrayRef order(CFTypeRef p){assert(p&&locked);return NULL;}
static Boolean add(CFTypeRef p,CFTypeRef k){assert(p&&locked&&!member);member=CFRetain(k);++added;return true;}
static CFStringRef id(CFTypeRef p){assert(p&&locked);return p;}
static Boolean enabled(CFTypeRef p){assert(p&&locked);return !disabled;}
static void *resolve(void *h,const char *n){
    assert(h);
#define MAP(k,f) if(!strcmp(#k,n))return (void*)f
    MAP(SCPreferencesCreate,prefs);MAP(SCPreferencesLock,lock);MAP(SCPreferencesUnlock,unlock);
    MAP(SCPreferencesGetValue,get);MAP(SCPreferencesSetValue,put);
    MAP(SCPreferencesCommitChanges,commit);MAP(SCPreferencesApplyChanges,apply);
    MAP(SCNetworkServiceCopy,serviceCopy); MAP(SCNetworkSetCopyCurrent,current);
    MAP(SCNetworkSetCreate,create); MAP(SCNetworkSetSetCurrent,selectSet);
    MAP(SCNetworkSetCopyServices,members); MAP(SCNetworkSetAddService,add);
    MAP(SCNetworkServiceGetServiceID,id); MAP(SCError,scerror);
    MAP(SCNetworkServiceGetEnabled,enabled); MAP(SCNetworkSetGetServiceOrder,order);
    MAP(SCNetworkSetGetSetID,selectedSet); MAP(SCDynamicStoreCopyValue,copySetup);
    assert(0);return NULL;
}
#define dlopen(a,b) ((void*)&locked)
#define dlsym resolve
#include "registration.inc"
enum Mode { Clean, FailedCommit, Retry, AlreadyThere, Appears, ChangedSet, Disabled, Edited,
            Unknown, Bad, OtherDevice, RetryFails };
static void registration(FILE *out,enum Mode test) {
    settings=dict();member=NULL;setID=CFSTR("first");
    applied=committed=added=sets=disabled=0;reads=0;setup=Missing;
    fail=test!=Clean;commitFails=test==FailedCommit;
    char service[128]={0};
#define REGISTER() configure_system_wifi(out,service,CFSTR("en4"))
    int first=REGISTER();assert(!locked&&member);
    assert(first==(test==Clean?0:EIO)&&!!service[0]==(test==Clean));
    assert(!reads&&applied==(test==FailedCommit?0:1));
    if (test!=FailedCommit) {
        fail=test==RetryFails;
        if (test==Clean) assert(!REGISTER()&&!reads);
        else if (test==AlreadyThere) {
            setup=Visible;
            assert(!REGISTER()&&reads==1);
        } else {
            assert(REGISTER()==EAGAIN&&reads==1&&!service[0]&&applied==1);
            switch (test) {
                case ChangedSet:setID=CFSTR("next");break;
                case Disabled:disabled=1;break;
                case Edited:{
                    CFMutableDictionaryRef services=(CFMutableDictionaryRef)CFDictionaryGetValue(settings,CFSTR("NetworkServices"));
                    CFDictionaryRef old=CFDictionaryGetValue(services,member);
                    CFMutableDictionaryRef next=CFDictionaryCreateMutableCopy(NULL,0,old);
                    CFDictionarySetValue(next,CFSTR("UserDefinedName"),CFSTR("Edited"));
                    CFDictionarySetValue(services,member,next);CFRelease(next);break;
                }
                case Appears:setup=Visible;break;
                case Unknown:setup=Denied;break;
                case Bad:setup=BadShape;break;
                case OtherDevice:setup=Mismatch;break;
                default:break;
            }
            int status=REGISTER();
            if (test==Disabled) assert(status==EBUSY);
            else if (test>=Unknown) {
                assert(status==EIO&&!service[0]);
                fail=0;setup=Missing;
                for(int i=0;i<4;++i)assert(REGISTER()==EIO);
                setup=Visible;
                assert(!REGISTER());
            } else assert(!status&&service[0]);
        }
        assert(applied==((test==Retry||test==RetryFails)?2:1));
        disabled=0;setup=Missing;
        unsigned before=reads;
        assert(!REGISTER()&&service[0]&&reads==before&&!locked);
        assert(applied==((test==Retry||test==RetryFails)?2:1));
    }
    assert(committed==1&&added==1&&sets==1&&!locked);
    CFRelease(member);CFRelease(settings);
#undef REGISTER
}
#endif
int main(void) {
    testPending();
#ifdef PLR_LOCAL
    FILE *out=fopen("fixture.log","w+");assert(out);
    for (int i=Clean;i<=RetryFails;++i)registration(out,(enum Mode)i);
    fclose(out);
    puts("PASS expanded registrar, 12 RAM cases, one Commit, at most one retry, no live preferences");
#endif
    return 0;
}
