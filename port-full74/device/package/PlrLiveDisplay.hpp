// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrGopPublisher.hpp"

namespace plrlive {
// Issued by a kernel display controller after exclusive open. The controller
// holds renderer and all mappings alive until close. This structure cannot be
// supplied by a property, boot argument, platform descriptor or userspace.
constexpr const char *copyGrant="PLR110-Copy-Panel-Grant-v1";
struct Grant {
    IOService *controller;
    IOService *renderer;
    plrdisplayowner::Mode mode;
    uint64_t generation;
    bool (*pin)(IOService *,IOService *,uint64_t);
    bool (*running)(IOService *,IOService *,uint64_t);
    void (*unpin)(IOService *,IOService *,uint64_t);
    // Called on the validated head only. A positive ticket means the producer
    // finished writing this exact surface and holds a read lease until done.
    uint64_t (*read)(IOService *renderer,OSObject *surface);
    void (*done)(IOService *renderer,OSObject *surface,uint64_t ticket,IOReturn);
    // Sync the actual panel after the scanout store barrier. Command-mode
    // panels need a real trigger. Success requires ack of the same generation
    // and ticket. All callbacks are bounded and must not re-enter the queue.
    IOReturn (*present)(IOService *,IOService *,uint64_t generation,
                        IOMemoryMap *,uint64_t ticket,uint64_t *ack);
};
}
