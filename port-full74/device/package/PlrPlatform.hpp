// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <IOKit/IOService.h>
extern "C" {
#include <GeniSpi.h>
}
namespace plrgroup { struct Inventory; }
IOReturn plr_supply_volumes(OSObject *, const plrgroup::Inventory *);
// Called by the trusted platform owner, never populated from userspace or a raw DT.
// Holds exclusive GENI/IRQ ownership from acquire through release, including any
// DMA buffers, cache callbacks, clock votes, power rails and IOMMU mappings.
struct PlrTouchBus {
    OSObject *owner;
    IOService *nub;
    bool (*acquire)(OSObject *,geni_spi *,unsigned *clockHz,unsigned *source);
    bool (*asserted)(OSObject *);
    void (*release)(OSObject *);
};
IOReturn plr_supply_touch(const PlrTouchBus &);
