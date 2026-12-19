// SPDX-License-Identifier: BSD-2-Clause-Patent
// Replaces the existing matchesBoot within its anonymous namespace.
struct PlrPmapProbe {
    bool page(uintptr_t va,uint64_t pa,bool writable){
        if(va<VM_MIN_KERNEL_ADDRESS || va>VM_MAX_KERNEL_ADDRESS-4095 ||
           (pa>>PAGE_SHIFT)>UINT32_MAX ||
           pmap_valid_page(static_cast<ppnum_t>(pa>>PAGE_SHIFT)) ||
           ml_vtophys(va)!=pa)return false;
        const uint64_t expected=ARM_PTE_NX|ARM_PTE_PNX|
            ARM_PTE_AP(static_cast<uint64_t>(writable?AP_RWNA:AP_RONA));
        return pmap_get_arm64_prot(kernel_pmap,va)==expected;
    }
    void yield(unsigned i){ if((i&3)==3)IOSleep(1); }
};
#include "PlrBootPage.inc"
bool matchesBoot(const plrgroup::Inventory &inv){
    static_assert(sizeof(boot_args)==0x480 && __builtin_offsetof(boot_args,memSizeActual)==0x478);
    static_assert(__builtin_offsetof(boot_args,deviceTreeP)==0x60 && __builtin_offsetof(boot_args,Video)==0x28);
    uint64_t pa=0;
    const void *args=PlrOriginalBootPage(pa);
    if(!args)return false;
    auto *receipt=IOMallocType(PlrReceipt);
    if(!receipt)return false;
    PlrPmapProbe probe;
    bool ok=PlrReadReceipt(args,PLR_ARGS_PAGE,pa,receipt) &&
            plrowner::checkLive(*receipt,inv,probe);
    IOFreeType(receipt,PlrReceipt);
    return ok;
}
