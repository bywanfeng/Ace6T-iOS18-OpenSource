// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-only fixture. Do not invoke real SC sessions, interfaces or directories.
#include <CoreFoundation/CoreFoundation.h>
#include <SystemConfiguration/SCDynamicStore.h>
#include <dispatch/dispatch.h>
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#include <string.h>
#include "logic.inc"
static unsigned calls;
static int error, unavailable;
static CFMutableDictionaryRef events;
static SCDynamicStoreRef make(CFAllocatorRef a,CFStringRef name,SCDynamicStoreCallBack cb,SCDynamicStoreContext *ctx) {
    assert(!a && name && !cb && !ctx);
    return unavailable?NULL:(SCDynamicStoreRef)CFRetain(CFSTR("mock"));
}
static int last(void) {return error;}
static CFPropertyListRef get(SCDynamicStoreRef store,CFStringRef key) {
    assert(store);
    if(calls++%2==0) {
        assert(CFEqual(key, CFSTR("Plugin:InterfaceNamer")));
        return CFRetain(events);
    }
    assert(CFEqual(key,CFSTR("State:/Plugin/InterfaceNamer")));
    error=1004;
    return NULL;
}
static void put(CFStringRef key,double value) {
    CFNumberRef n=CFNumberCreate(NULL,kCFNumberDoubleType,&value);
    CFDictionarySetValue(events,key,n); CFRelease(n);
}
int main(void) {
    struct PlrNamerAPI api = {0};
    struct PlrNamerResult v[2];
    plr_namer_read(&api,v);
    assert(!v[0].state && !v[1].state);
    api=(struct PlrNamerAPI){make,get,last};unavailable=1;
    plr_namer_read(&api,v); assert(v[0].state==1 && v[1].state==1);
    error=1003;plr_namer_read(&api,v);assert(v[0].state==6 && v[1].state==6);
    unavailable=0;error=0;
    assert(plr_namer_decode(NULL,1004).state==2 && plr_namer_decode(NULL,91).state==3);
    assert(plr_namer_decode(kCFBooleanTrue,0).state==4);
    events=CFDictionaryCreateMutable(NULL,0,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(events,CFSTR("unrelated"),CFSTR("never forward this"));
    CFDictionarySetValue(events,CFSTR("COMPLETE"),CFSTR("not a starred key"));
    plr_namer_read(&api,v);assert(!v[0].marks && v[0].state==5 && v[1].state==2);
    put(CFSTR("*START*"),100.0);
    put(CFSTR("*QUIET*"),100.125);
    put(CFSTR("*STACK*"),102.0);
    put(CFSTR("*COMPLETE*"),100.875);
    put(CFSTR("*QUIET&NAMED*"),110.875);
    plr_namer_read(&api,v);
    assert(v[0].marks==107 && v[0].ms[0]==125 && v[0].ms[1]==875 && v[0].ms[2]==UINT32_MAX);
    char buf[192];
    int n=plr_namer_format(buf,sizeof buf,1234,3,v);assert(n>0 && (size_t)n==strlen(buf));
    assert(!strcmp(buf,"PLR ifname v1 ms=1234 n=3 state=5 marks=107 alias=2 alt=0 quiet=125 complete=875 timeout=4294967295\n"));
    assert(!plr_namer_format(buf,8,1234,3,v));
    put(CFSTR("*TIMEOUT*"),200.0); put(CFSTR("*TIMEOUT&NAMED*"),200.5); put(CFSTR("*UPGRADED*"),201.5);
    plr_namer_read(&api,v);assert(v[0].ms[2]==100000 && v[0].marks==255);
    put(CFSTR("*TIMEOUT*"),5.0);
    plr_namer_read(&api,v);assert(v[0].ms[2]==UINT32_MAX && v[0].marks==255);
    put(CFSTR("*TIMEOUT*"),1e100);put(CFSTR("*COMPLETE*"),INFINITY);put(CFSTR("*QUIET*"),NAN);
    plr_namer_read(&api,v);assert(v[0].state==4 && v[0].marks==252);
    for(unsigned j=0;j<3;j++)assert(v[0].ms[j]==UINT32_MAX);
    CFDictionarySetValue(events,CFSTR("*START*"),kCFBooleanTrue);
    plr_namer_read(&api,v);assert(v[0].state==4 && !(v[0].marks&64));
    CFRelease(events);
    assert(calls==12);
    puts("PASS host-only InterfaceNamer two stores, elapsed marks, missing/denied/malformed, clock reversal, bounded formatting");
}
