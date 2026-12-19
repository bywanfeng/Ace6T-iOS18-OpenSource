// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// PLR110 live.dts, MDSS 13.0. Read-only subset of OPD2515's
// dumpMdssAndPipes/dumpIntf at 342eadca. Never change clocks or enable counters.
namespace plrdpu {
constexpr uint64_t base=0x09800000;
constexpr unsigned span=0x191000; // through INTF2, inside mdp_phys
constexpr uint32_t version=0xd0010000;
struct Pipe {uint32_t address,stride,size,xy;};
struct Route {
    uint32_t revision,interfaces;
    Pipe vig[4];
};
template<class Read> Route inspect(Read read) {
    Route r{};
    r.revision=read(0);
    if(r.revision!=version)return r;
    // Report the union of CTL_INTF_ACTIVE, without assuming CTL0 owns DSI0.
    for(unsigned off=0x20000;off<=0x25000;off+=0x1000)
        r.interfaces|=read(off+0xf4);
    for(unsigned i=0;i<4;i++){
        const unsigned rec=0x2c000+i*0x9000+0x1000;
        r.vig[i]={read(rec+0x4c),read(rec+0x5c)&65535,read(rec+0x14),read(rec+0x18)};
    }
    return r;
}
struct Counts {uint32_t one,two;};
template<class Read> Counts counters(Read read,uint32_t active) {
    // The two interfaces can feed a single split panel. Never add them.
    return {active&2u ? read(0x18f0ac) : 0u, active&4u ? read(0x1900ac) : 0u};
}
}
