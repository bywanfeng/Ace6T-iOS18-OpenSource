// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrVolumeLease.hpp"

namespace plrboard {
// Trusted kernel platform service only. A successful lock prevents any other
// CPU mapping, reclaim, DMA remap or restart affecting the entire pool. It
// must survive service detach and remain valid until the final release.
// No callback or object pointer in this ABI comes from a firmware byte stream.
struct LockInfo {
    uint64_t epoch;
    plrgroup::Interval xnu;
    uint64_t generation; // live exclusion monitor's own generation, not EFI epoch
};
enum class Hazard : unsigned { OtherCPU=1, DeviceDMA=2, TranslationTable=3,
                               Reserved=4, Preloaded=5, NonWriteBack=6 };
using Visit=bool (*)(void *,Hazard,uint64_t,uint64_t);
struct Resources {
    OSObject *platform;
    // Return a new retained reference on success. Null means no acquisition.
    OSObject *(*lock)(OSObject *,LockInfo *);
    // Claim one independently owned DRAM object. Reservation returned by the
    // allocator is immutable and live for the returned object's lifetime.
    OSObject *(*claim)(OSObject *,unsigned,plrgroup::Reservation *);
    // Complete the old producer's handoff and query the actual memory type.
    plrvol::Cache (*synchronize)(OSObject *,OSObject *,const plrgroup::Reservation &);
    // Enumerate ALL live foreign aliases, DMA translations, reserved/preloaded
    // ranges, non-coherent memory and table pools for all masters, or fail.
    // A bypass-capable, unknown or mutable master must fail the enumeration.
    bool (*enumerate)(OSObject *,Visit,void *);
    // Recheck the same immutable exclusion lock and current generation.
    bool (*current)(OSObject *,const LockInfo &);
    // Called after consumer mappings are gone. Complete dirty cache handling,
    // drain pending use and acknowledge safe release for ALL acquired objects.
    // False retains every object until cold reset.
    bool (*retire)(OSObject *,OSObject *const *,unsigned,const LockInfo &);
};
}
// Sleepable kernel context only after IOKit initialization. Returns the
// queue result, not publication status. All Resources references are borrowed.
IOReturn plr_adopt_volume_resources(const plrboard::Resources &);
