// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrDisplayOwner.hpp"
namespace plrdisplayowner {
// Inputs are retained kernel services. The panel's index-zero memory is an
// existing active BGRA framebuffer. The renderer calls offerFrame only after
// its CPU write/unlock completes and cannot reuse the image until consumed.
// All callbacks must be non-reentrant. consumed must not sleep.
struct Panel {
    IOService *hardware;
    IOService *renderer;
    Mode mode;
    bool (*pin)(IOService *,IOService *);
    bool (*running)(IOService *,IOService *);
    void (*unpin)(IOService *,IOService *);
    void (*consumed)(IOService *,OSObject *,uint64_t,IOReturn);
    uint64_t (*prepare)(IOService *,IOService *,OSObject *);
    IOReturn (*refresh)(IOService *,IOService *,IOMemoryMap *,uint64_t);
};
IOReturn publishPanel(const Panel &,IOService **result);
IOReturn offerFrame(IOService *published,IOService *renderer,OSObject *surface,uint64_t sequence);
IOReturn cancelFrame(IOService *published,IOService *renderer,OSObject *surface,uint64_t sequence);
}
