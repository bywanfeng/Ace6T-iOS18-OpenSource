// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrPlatform.hpp"
#include "PlrGpi.hpp"
#include <IOKit/IODeviceMemory.h>

namespace plrhbp {
// Kernel-only, typed handoff. All callback contexts belong to the retained
// resources service and remain valid through end(). Never read from the DT.
struct Grant {
    IOService *resources;
    IODeviceMemory *engine;
    IODeviceMemory *wrapper;
    geni_io io;
    geni_io wrapperRead;
    // begin must hold the SPI/IRQ domain, clocks, power and pin configuration
    // until end. It returns the actual GENI input clock and divider selector.
    bool (*begin)(IOService *, IOService *nub, unsigned *hz, unsigned *select);
    bool (*asserted)(IOService *);
    void (*end)(IOService *);
    // Return a dormant lane only. Its owner pins a packed 4K descriptor
    // page and two payload pages. No DMA may start before Lease::arm.
    // held and ops.check cover the same generation. end releases pins
    // only after rollback or verified queue stop and both unmaps.
    bool (*gpi)(IOService *,plrgpi::Channel *)=nullptr;
};
constexpr const char *category = "plr-hbp-spi";
constexpr const char *query = "PLR110-copy-spi4-resources-v3";
// A private provider may supply the same grant when the platform nub has
// no board callback. The caller releases the returned resource reference.
bool copyBoardGrant(IOService *nub,Grant &out);
bool isBoard(IOService *owner);
bool setupBoardDma(geni_spi &spi);
// For controllers that become ready after their platform nub has matched.
IOReturn publish(IOService *nub, const Grant &grant);
bool running(OSObject *owner);
int sendPacket(OSObject *owner,const uint8_t *,uint8_t *,size_t);
}
