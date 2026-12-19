// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrLiveDisplay.hpp"

namespace plrbridge {
// Observed boot geometry has no ownership, refresh or format semantics.
struct Geometry {
    uint64_t physical,bytes,stride;
    uint32_t width,height;
};
bool observe(Geometry &);

// read/done use the renderer service. All other callbacks take the real
// hardware owner and its exclusive client. The owner provides its actual
// mode, generation, contiguous index-zero device memory and cache policy.
// reserve() must pin the mapping, power, refresh and writer exclusion until
// release(). No callback is supplied by DT or by a boot argument.
struct Backend {
    IOService *hardware;
    IOService *renderer;
    bool (*reserve)(IOService *,IOService *,plrdisplayowner::Mode *,uint64_t *);
    bool (*active)(IOService *,IOService *,uint64_t);
    void (*release)(IOService *,IOService *,uint64_t);
    uint64_t (*read)(IOService *,OSObject *);
    void (*done)(IOService *,OSObject *,uint64_t,IOReturn);
    IOReturn (*present)(IOService *,IOService *,uint64_t,IOMemoryMap *,uint64_t,uint64_t *);
};
// Invoke from the owner once hardware and renderer are ready. The returned
// service is retained. Terminate synchronously and release before teardown.
IOReturn publish(const Backend &, IOService **);
}
