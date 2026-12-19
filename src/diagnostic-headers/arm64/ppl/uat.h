#pragma once
// Analysis declarations inferred from calls in public pmap.c. No implementations
// are supplied here. Register and memory contracts are not established.
extern void uat_bootstrap(void);
extern void *ptep_get_iommu(const volatile void *entry);
extern void pmap_ppl_lockdown_pages(vm_address_t, vm_size_t, unsigned long, bool);
extern void pmap_ppl_unlockdown_pages(vm_address_t, vm_size_t, unsigned long, bool);
// Definition exists at the end of Apple's pmap.c.
static void pmap_phys_write_disable(vm_address_t);
