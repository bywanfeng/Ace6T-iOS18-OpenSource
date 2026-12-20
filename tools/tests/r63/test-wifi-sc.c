// SPDX-License-Identifier: BSD-2-Clause-Patent
// No configd, network preferences or real network service. Match the worker's
// calls against RAM callbacks. Dynamic loader and all SC calls are stand-ins.
#include <CoreFoundation/CoreFoundation.h>
#include <stdbool.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
static int calls, locked, busy, disabled, fail;
static void *plr_configuration(void) {return &calls;}
static CFTypeRef prefs(CFAllocatorRef a, CFStringRef b, CFStringRef c) {
    assert(!a && b && !c);return CFRetain(CFSTR("prefs"));
}
static Boolean take(CFTypeRef p, Boolean wait){
    assert(p && !wait && !locked);return (locked=!busy);
}
static Boolean release(CFTypeRef p){assert(p&&locked);locked=0;return true;}
static Boolean apply(CFTypeRef p){assert(p&&locked);++calls;return !fail;}
static CFTypeRef current(CFTypeRef p){assert(p&&locked);return CFRetain(p);}
static CFArrayRef members(CFTypeRef p){return CFArrayCreate(NULL,&p,1,&kCFTypeArrayCallBacks);}
static CFStringRef service(CFTypeRef p){assert(p&&locked);return CFSTR("sample");}
static Boolean enabled(CFTypeRef p){assert(p&&locked);return !disabled;}
static CFTypeRef interface(CFTypeRef p){return p;}
static CFStringRef name(CFTypeRef p){assert(p&&locked);return CFSTR("en4");}
static void *resolve(void *handle, const char *symbol) {
    assert(handle==&calls);
#define METHOD(n,f) if (!strcmp(symbol,#n)) return (void*)(f)
    METHOD(SCPreferencesCreate,prefs);
    METHOD(SCPreferencesLock,take);
    METHOD(SCPreferencesUnlock,release);
    METHOD(SCPreferencesApplyChanges,apply);
    METHOD(SCNetworkSetCopyCurrent,current);
    METHOD(SCNetworkSetCopyServices,members);
    METHOD(SCNetworkServiceGetServiceID,service);
    METHOD(SCNetworkServiceGetEnabled,enabled);
    METHOD(SCNetworkServiceGetInterface,interface);
    METHOD(SCNetworkInterfaceGetBSDName,name);
    assert(0);return NULL;
}
#define dlsym resolve
#include "actual-apply.inc"
int main(void) {
    unsigned missing=0; bool tried=false;
    const int observations[]={-1,0,1,0,-1,0,0,0,0};
    for(unsigned i=0;i<9;i++)
        assert(plr_missing_twice(observations[i],&missing,&tried)==(i==6));
    assert(plr_reapply("en4","unknown")==ENOENT);
    assert(plr_reapply("en7","sample")==ENOENT);
    disabled=1; assert(plr_reapply("en4","sample")==ENOENT);
    busy=1; assert(plr_reapply("en4","sample")==EBUSY);
    assert(!calls && !locked);
    disabled=busy=0;fail=1;
    assert(plr_reapply("en4","sample")==EIO && calls==1 && !locked);
    fail=0;assert(!plr_reapply("en4","sample") && calls==2 && !locked);
    puts("PASS SC matching enabled service, one apply after repeated absence, lock contention, refusal and failure");
}
