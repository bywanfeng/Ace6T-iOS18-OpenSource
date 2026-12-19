// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "PlrGpiService.h"
#include <ArmSmmu4KLive.h>
#include <ArmSmmu4KStreams.h>
namespace plrgpi {
// An exclusive lease on two already attached, empty, lower-only domains.
// The owner keeps both table allocators disjoint from all DMA pages, holds
// the global route lock and quiesces every master sharing either SID.
// Neither the DT nor this consumer grants ownership or selects a bank.
struct Domain {
    const ArmSmmu4KLiveArena *arena;
    ArmSmmu4KLiveState *state;
    const ArmSmmu4KContextConfig *context;
    const ArmSmmu4KStreamState *route;
};
enum class Start { Refused, Armed, Uncertain };
struct Lease {
    const ArmSmmu4KIo *io;
    const ArmSmmu4KLiveVisibility *visibility;
    Domain rings, data;
    // Resolve a whole dedicated pinned WB/inner page under this generation.
    // The pages stay pinned through end(), indefinitely on quarantine.
    bool (*resolve)(void *,uint64_t,const volatile void *,uint64_t *);
    // Refused guarantees NO start. Partial or uncertain starts retain DMA.
    Start (*arm)(void *,uint64_t,const PlrGpiConfig &);
};
struct Channel {
    void *ctx;
    uint8_t *tx,*rx;
    uint64_t txIO,rxIO,generation;
    unsigned setupCycles;
    bool (*held)(void *,uint64_t);
    bool (*prepare)(void *,unsigned txBytes,unsigned rxBytes);
    PlrGpiConfig config;
    bool (*complete)(void *,unsigned txBytes,unsigned rxBytes);
    // After an uncertain completion this must retain all live mappings and
    // allocations. A later end() cannot return those pages to the allocator.
    void (*quarantine)(void *);
    Lease dma;
};
struct Link {
    Channel lane;
    PlrGpiService queue;
    uint32_t clock;
    unsigned phase;
    ArmSmmu4KRange pages[3]; // packed rings, TX, RX
};
// Called only under the link state transition, with the masters idle.
Start mapAndArm(Link &);
bool unmapStopped(Link &);
// One activation per device. All transfers use a single serialized worker.
bool configure(Link &,const Channel &,unsigned hz,unsigned select);
bool available(const Link &);
bool drain(Link &);
int packet(Link &,const uint8_t *tx,uint8_t *rx,size_t bytes);
}
