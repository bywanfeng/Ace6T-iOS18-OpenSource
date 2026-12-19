// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <IOKit/IOService.h>
#include <IOKit/IODeviceMemory.h>

namespace plrpanel {
// A live kernel service supplies this lease. begin() holds exclusive BGRA
// scanout, refresh and panel power, with console writes suspended, until
// end(). active() must be nonblocking. No fields are taken from a DT blob.
struct ScanLease {
    IOService *resource;
    IODeviceMemory *range;
    IOMemoryMap *mapping;
    bool (*begin)(IOService *, IOService *client, IOMemoryMap *);
    bool (*active)(IOService *, IOService *client, IOMemoryMap *);
    void (*end)(IOService *, IOService *client);
    // The owner holds the source immutable and reports completion for this
    // precise IOSurface. Optional for direct descriptor producers.
    bool (*cpuComplete)(IOService *, IOService *client, OSObject *surface)=nullptr;
    // Called once after every successful cpuComplete, including copy errors.
    IOReturn (*cpuReturned)(IOService *, IOService *, OSObject *, IOReturn)=nullptr;
};
// On success the caller owns the returned object. Terminate and release it
// before relinquishing the resource. Registration can complete asynchronously.
IOReturn createScanout(const ScanLease &lease, IOService **result);
IOMemoryMap *copyActiveScanout(IOService *provider);
void quiesceScanout(IOService *provider);
IOReturn submitLegacyCpu(IOService *provider, IOMemoryMap *current, OSObject *surface);
IOReturn submitLegacyBlank(IOService *provider, IOMemoryMap *current);
// Only a completed, immutable single CPU layer is accepted. The caller holds
// the producer reference from validation through return. No GPU fence is implied.
IOReturn submitCpuSurface(IOService *provider, OSObject *surface);
// A kernel producer that has already pinned its allocation may supply its
// descriptor directly. The consumer prepares it for the read and balances it.
IOReturn submitCpuFrame(IOService *provider, IOMemoryDescriptor *memory,
    uint64_t allocation, uint64_t stride, uint64_t width, uint64_t height,
    uint32_t format, uint32_t planes);
}
