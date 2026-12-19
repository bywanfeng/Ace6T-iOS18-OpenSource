/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <mach/vm_param.h>
#include <vm/vm_kern_xnu.h>
#include <vm/vm_map_xnu.h>
#include <arm/pmap.h>
#include "PlrWire.h"
#include "PlrVolumeMap.h"

/* XNU 11417 arm/io_map.c registers a dedicated submap for wired IO.
 * The PLR110 compact 22G100 layout has 40 spans, all multiples of 16 KiB.
 * Reserve virtual addresses only. The extra granule covers a 4 KiB-aligned
 * submap start. No allocation of volume data or authority over physical
 * frames is implied by this reservation. */
#define PLR_MAP_BYTES (0x214714000ULL + PLR_FW_GRANULE)
_Static_assert(PLR_FW_GRANULE == 16384 && PLR_FW_COUNT == 40, "PLR110 layout");
static __startup_data struct mach_vm_range plr_volume_range;
static SECURITY_READ_ONLY_LATE(vm_map_t) plr_volume_submap;
KMEM_RANGE_REGISTER_STATIC(plr_volume_submap, &plr_volume_range, PLR_MAP_BYTES);

__startup_func
static void PlrVolumeMapInit(void) {
    vm_map_will_allocate_early_map(&plr_volume_submap);
    plr_volume_submap=kmem_suballoc(kernel_map,&plr_volume_range.min_address,PLR_MAP_BYTES,
        VM_MAP_CREATE_NEVER_FAULTS|VM_MAP_CREATE_DISABLE_HOLELIST,
        VM_FLAGS_FIXED|VM_FLAGS_OVERWRITE,KMS_PERMANENT|KMS_NOFAIL,
        VM_KERN_MEMORY_IOKIT).kmr_submap;
}
STARTUP(KMEM,STARTUP_RANK_LAST,PlrVolumeMapInit);

vm_map_t PlrVolumeMapGet(void) {
    return plr_volume_submap;
}
