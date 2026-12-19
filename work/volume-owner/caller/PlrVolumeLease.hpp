// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#if defined(KERNEL)
#include <IOKit/IOReturn.h>
#endif
#include "PlrLease.hpp"
#include "PlrWire.h"

namespace plrvol {
enum class Cache : unsigned { Unknown, NormalWriteBack };
// A board-owned inventory of exclusive physical reservations, independent
// of the ADT. The retained board owner must keep all other CPU and DMA
// mappings excluded, the caches synchronized and these extents frozen.
struct Pin {
    plrgroup::Reservation reservation;
    Cache cache;
    unsigned aliases;
    unsigned dmaMappings;
};
struct Lease {
    uint64_t epoch;
    plrgroup::Interval xnu;
    unsigned count;
    Pin pins[PLR_FW_COUNT];
};
}
class OSObject;
// Kernel board owner only, callable once IOKit allocation is available.
// Borrowed arguments, retained and copied on success. No registry or user
// pointer can submit a lease. A successful offer queues work, not a mount.
IOReturn plr_offer_volume_lease(OSObject *, const plrvol::Lease *);
// Called only from the existing storage worker, with no matching lock.
void plr_dispatch_volume_lease(bool closing, bool active);
