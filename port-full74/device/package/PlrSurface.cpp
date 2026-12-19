// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrScanout.hpp"
#include "PlrCallers.hpp"

// Seven IOSurface getters, pinned to the 22G100 D74AP ABI.
extern "C" IOMemoryDescriptor *native_legacy_surface_descriptor(OSObject *);
extern "C" uint64_t native_legacy_surface_width(OSObject *),native_legacy_surface_height(OSObject *);
extern "C" uint64_t native_legacy_surface_stride(OSObject *),native_legacy_surface_allocation(OSObject *);
extern "C" uint32_t native_legacy_surface_format(OSObject *),native_legacy_surface_planes(OSObject *);

namespace plrpanel {
bool matchesLockedFrame(OSObject *surface,const Frame &frame) {
    return surface && surface->metaCast("IOSurface") &&
        native_legacy_surface_descriptor(surface)==frame.canvas &&
        native_legacy_surface_width(surface)==frame.width &&
        native_legacy_surface_height(surface)==frame.height &&
        native_legacy_surface_stride(surface)==frame.stride &&
        native_legacy_surface_allocation(surface)==frame.allocation &&
        native_legacy_surface_format(surface)==frame.format &&
        native_legacy_surface_planes(surface)==frame.planes;
}
IOReturn submitSurfaceFrame(IOService *,OSObject *,IOMemoryMap *,IOMemoryDescriptor *,
    uint64_t,uint64_t,uint64_t,uint64_t,uint32_t,uint32_t);
static IOReturn submitSurface(IOService *provider,IOMemoryMap *current,OSObject *surface) {
    if (!provider || !surface || !surface->metaCast("IOSurface")) return kIOReturnBadArgument;
    surface->retain();
    auto *memory=native_legacy_surface_descriptor(surface);
    IOReturn result=kIOReturnBadArgument;
    if (memory && memory->metaCast("IOMemoryDescriptor")) {
        result=submitSurfaceFrame(provider,current?surface:nullptr,current,memory,native_legacy_surface_allocation(surface),
           native_legacy_surface_stride(surface),native_legacy_surface_width(surface),
           native_legacy_surface_height(surface),native_legacy_surface_format(surface),
           native_legacy_surface_planes(surface));
    }
    surface->release();
    return result;
}
IOReturn submitCpuSurface(IOService *provider,OSObject *surface) {
    return submitSurface(provider,nullptr,surface);
}
IOReturn submitLegacyCpu(IOService *provider,IOMemoryMap *current,OSObject *surface) {
    if (!current) return kIOReturnBadArgument;
    return submitSurface(provider,current,surface);
}
}
