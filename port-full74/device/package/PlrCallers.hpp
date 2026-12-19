// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrDisplay.hpp"
#include "PlrPlatform.hpp"
#include <IOKit/IOMessage.h>

// Kernel-to-kernel only. An IOResources entry must be a retained IOService,
// not DT data or a property containing raw addresses or callbacks.
namespace plrpanel {
constexpr const char *touchOwner = "PLR110-S3910-controller";
constexpr const char *touchQuery = "PLR110-copy-S3910-bus-v1";
constexpr const char *scanGrant = "PLR110-check-active-scanout-v1";
constexpr UInt32 frameReady = iokit_vendor_specific_msg(0x1d1);
constexpr uint32_t bgra = 0x42475241;
struct Frame {
    IOMemoryMap *scan;            // live, writable, exclusive boot scanout
    IOMemoryDescriptor *canvas;   // completed immutable surface until return
    uint64_t allocation, stride;
    uint32_t width, height, format, planes;
};
// The provider publishes itself under touchOwner only when the clock, power,
// IRQ line and SPI domain are ready to lease. touchQuery produces a borrowed
// PlrTouchBus owned by that provider, for the exact requesting platform nub.
IOReturn offerTouch(IOService *client, IOService *nub);
// Must be called from a sleepable, serialized context after producer completion.
// The provider validates the exclusive lease on this precise scanout map.
IOReturn present(IOService *client, IOService *owner, const Frame &frame);
}
