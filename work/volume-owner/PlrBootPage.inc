// SPDX-License-Identifier: BSD-2-Clause-Patent
// XNU 11417 arm_init.c copies only sizeof(boot_args) into const_boot_args.
// DarwinBoot places the original arguments page immediately before the ADT.
// Verify its live translation against the immutable copy before reading the
// extra receipt. This lookup neither creates a mapping nor grants ownership.
static const void *PlrOriginalBootPage(uint64_t &pa) {
    static_assert(sizeof(boot_args)==0x480 && PLR_ARGS_PAGE==4096);
    const auto *copy=static_cast<const uint8_t *>(PE_state.bootArgs);
    if(!copy || PAGE_SHIFT!=12 || !PE_state.deviceTreeHead)return nullptr;
    const uint64_t base=PlrFwRead(copy+8,8),physical=PlrFwRead(copy+16,8);
    const uint64_t length=PlrFwRead(copy+24,8),top=PlrFwRead(copy+32,8);
    const uint64_t tree=PlrFwRead(copy+0x60,8),n=PlrFwRead(copy+0x68,4);
    if(length!=PLR_FW_XNU || physical<0x8c0000000ULL || physical>0xbe0000000ULL-length ||
       base<VM_MIN_KERNEL_ADDRESS || base>VM_MAX_KERNEL_ADDRESS-(length-1) ||
       ((physical|base|top)&(PLR_FW_GRANULE-1)) || top>physical+length ||
       !n || n>(16ULL<<20) || n!=PE_state.deviceTreeSize ||
       tree!=reinterpret_cast<uintptr_t>(PE_state.deviceTreeHead) ||
       tree<base+PLR_ARGS_PAGE || tree-base>length-n)return nullptr;
    const uint64_t page=tree-PLR_ARGS_PAGE,expected=physical+(page-base);
    if((page&(PLR_FW_GRANULE-1)) || expected+PLR_ARGS_PAGE+n>top ||
       ml_vtophys(page)!=expected || ml_vtophys(tree-1)!=expected+PLR_ARGS_PAGE-1 ||
       ml_vtophys(tree)!=expected+PLR_ARGS_PAGE ||
       !pmap_valid_page(static_cast<ppnum_t>(expected>>12)))return nullptr;
    const auto *original=reinterpret_cast<const uint8_t *>(static_cast<uintptr_t>(page));
    for(unsigned i=0;i<sizeof(boot_args);++i)if(copy[i]!=original[i])return nullptr;
    pa=expected;
    return original;
}
