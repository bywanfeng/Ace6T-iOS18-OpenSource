// SPDX-License-Identifier: BSD-2-Clause-Patent
// Drive the shipped delegate and lookup routines without a physical radio.
#import <Foundation/Foundation.h>
#include <cassert>
#include <initializer_list>
#include <cstdio>
#include <ptrauth.h>
#include "PlrWifiUI.h"

using namespace plrwifiui;
static BOOL prior;
static int nativeCalls;
static BOOL advertised(id, SEL) {
    ++nativeCalls;
    return prior;
}
static void delegate() {
    original = advertised;
    prior = YES;
    auto now = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
    // Model the 22G100 caller's availability branch only. No SFClient or
    // credentials are created, and no delay is measured or manufactured.
    bool before = advertised(nil, nullptr);
    evidence.publish(Observation::Absent, now);
    bool after = supports(nil, nullptr);
    assert(before && !after);
    evidence.publish(Observation::Present, now);
    assert(supports(nil, nullptr));
    evidence.publish(Observation::Unknown, now);
    assert(supports(nil, nullptr));
    prior = NO;
    assert(!supports(nil, nullptr) && nativeCalls == 5);
    Evidence e;
    assert(e.supports(true,1));
    e.publish(Observation::Absent,10);
    assert(e.supports(true,9));
    assert(!e.supports(true,10));
    assert(!e.supports(true,10+3*NSEC_PER_SEC-1));
    assert(e.supports(true,10+3*NSEC_PER_SEC));
    assert(!e.supports(false,10+3*NSEC_PER_SEC));
    printf("22G100 optional check branch with no BLE transport: old=%d new=%d. Original veto, recovery, unknown and expiry checked.\n", before, after);
}
static unsigned objects, iterators, object, iterator;
static kern_return_t result;
static boolean_t validIterator;
static void registry() {
    Registry r;
    r.matching = [](const char *) -> CFMutableDictionaryRef {
        return CFDictionaryCreateMutable(nullptr,0,nullptr,nullptr);
    };
    r.services = [](mach_port_t, CFDictionaryRef d, io_iterator_t *it) -> kern_return_t {
        CFRelease(d); *it=iterator; return result;
    };
    r.valid = [](io_iterator_t) -> boolean_t {return validIterator;};
    r.next = [](io_iterator_t) -> io_object_t {return object;};
    r.release = [](io_object_t o) -> kern_return_t {
        if (o==iterator) ++iterators;
        else { assert(o==object); ++objects; }
        return KERN_SUCCESS;
    };
    assert(r.lookup("fixture")==Observation::Absent);
    result=KERN_FAILURE;
    assert(r.lookup("fixture")==Observation::Unknown);
    iterator=2;
    assert(r.lookup("fixture")==Observation::Unknown);
    result=KERN_SUCCESS;
    assert(r.lookup("fixture")==Observation::Unknown);
    validIterator=true;
    assert(r.lookup("fixture")==Observation::Absent);
    object=5;
    assert(r.lookup("fixture")==Observation::Present);
    r.next=nullptr;
    assert(r.lookup("fixture")==Observation::Unknown);
    assert(objects==1 && iterators==4);
    for (int i=0;i<6;i++) {
        for (auto injected : {Observation::Unknown,Observation::Absent,Observation::Present}) {
            int call=0;
            auto actual=transport([&](const char *name) {
                int index=call++;
                bool control = !strcmp(name,"IOAcceleratorES");
                assert(control == !index);
                return index==i ? injected : control ? Observation::Present : Observation::Absent;
            });
            assert(actual==(i==0 && injected!=Observation::Present ? Observation::Unknown :
                   i==0 || i==5 ? Observation::Absent : injected));
        }
    }
}

static void image() {
    struct { mach_header_64 h; uuid_command u; } x{};
    x.h.magic = MH_MAGIC_64; x.h.filetype=MH_DYLIB;
    x.h.ncmds = 1; x.h.sizeofcmds=sizeof(x.u);
    x.u.cmd=LC_UUID; x.u.cmdsize=sizeof(x.u);
    const char *key="F58918B2-994C-312C-9D77-7119096F0582";
    assert(uuid_parse(key, x.u.uuid)==0);
    auto h = reinterpret_cast<mach_header *>(&x.h);
    assert(correctImage(h));
    assert(!install(Nil,h));
    assert(!install([NSObject class],h));
    x.u.uuid[15]^=1;
    assert(!correctImage(h));
    x.u.uuid[15]^=1;
    x.h.sizeofcmds--;
    assert(!correctImage(h));
    x.h.sizeofcmds++;
    x.u.cmdsize=0;
    assert(!correctImage(h));
    assert(!correctImage(nullptr));
}

int main() {
    @autoreleasepool { delegate(); registry(); image(); }
}
