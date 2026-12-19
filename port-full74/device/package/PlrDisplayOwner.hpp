// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrLegacyStart.hpp"

namespace plrdisplayowner {
// Published by the board service that actually owns the active panel.
// The interface is exclusively kernel-to-kernel. No raw pointer properties.
constexpr const char *resource="PLR110-Active-GOP";
constexpr const char *query="PLR110-Copy-Active-GOP-v1";
struct Mode {
    uint64_t physical,bytes,stride;
    uint32_t width,height,pixelFormat,cache;
};
// The owner opens the resource before calling query. Its device memory at
// index zero is one exact, stable framebuffer for the duration of this open.
// acquire() keeps refresh, clocks and all other scanout writers quiescent
// or owned until relinquish(). active() must not sleep or reenter the owner.
// acquireRead() returns a new monotonic ticket only for a completed CPU frame
// in the given immutable IOSurface and holds its read lock until releaseRead().
// Failed acquireRead() returns 0 with no obligations. No GPU wait is inferred.
bool consoleMatches(const Mode &mode);
struct Resource {
    IOService *owner;
    Mode mode;
    bool (*acquire)(IOService *,IOService *);
    bool (*active)(IOService *,IOService *);
    void (*relinquish)(IOService *,IOService *);
    uint64_t (*acquireRead)(IOService *,OSObject *);
    IOReturn (*refresh)(IOService *,IOMemoryMap *,uint64_t);
    void (*releaseRead)(IOService *,OSObject *,uint64_t,IOReturn);
};
}
