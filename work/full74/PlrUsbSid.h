/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * PLR110 XBL NAMEDNODE_USB0 and the live DWC3 tree agree on SID 0x40.
 * Adapt only the exact-stream invalidation from ArmSmmuDetachLib. Never
 * change S2CR, context banks, shared matches, UFS, or display streams.
 */
#pragma once
#define PLR_SID_VALID 0x80000040U
#define PLR_SID_REGS ((volatile UINT32 *)(UINTN)0x15000000)
/* Result bytes: number of SMRs, matches, masked matches, first index,
 * then the first matching S2CR. No context table walks. */
static inline UINT64 PlrUsbRoutes(volatile UINT32 *regs,volatile UINT64 *occupied) {
  UINT32 id=regs[0x20/4],limit=id&255;
  if(!limit || id==0xffffffffU || !(id&(1U<<27)))return 0;
  UINT64 info=(UINT64)limit<<56;
  for(UINTN i=0;i<limit;i++) {
    UINT32 smr=regs[0x800/4+i];
    if(!(smr>>31))continue;
    if(occupied)occupied[i>>6]|=1ULL<<(i&63);
    UINT32 mask=(smr>>16)&0x7fff;
    if((smr^0x40)&0xffff&~mask)continue;
    if(!(UINT8)(info>>48))info|=((UINT64)i<<32)|regs[0xc00/4+i];
    info+=1ULL<<48;
    if(smr!=PLR_SID_VALID)info+=1ULL<<40;
  }
  return info;
}

/* HALIOMMUDxe +1b6c..1be4 takes the first unused slot without checking
 * hardware for an inherited match. Run once after a successful attach
 * and before the very first HandleEvent (which arms DWC3). */
static inline UINT64 PlrUsbReconcile(volatile UINT32 *regs,UINT64 before,
                                    UINT64 attached,CONST volatile UINT64 *occupied) {
  if((before>>56)!=(attached>>56) || ((before>>40)&65535)!=0x100 ||
     ((attached>>40)&65535)!=0x200)return attached;
  UINTN old=(UINT8)(before>>32),limit=attached>>56;
  if(old>=limit || regs[0x800/4+old]!=PLR_SID_VALID ||
     regs[0xc00/4+old]!=(UINT32)before)return attached;
  UINTN fresh=0;
  while(fresh<limit && (occupied[fresh>>6]&(1ULL<<(fresh&63))))++fresh;
  if(fresh+1>=limit || fresh==old || regs[0x800/4+fresh]!=PLR_SID_VALID ||
     (regs[0xc00/4+fresh]&0x30000U)!=0)return attached;
  if(PlrUsbRoutes(regs,NULL)!=attached)return attached;
  /* The new, exact route already exists. Only retire VALID on the old
   * match. Do not create a window where USB DMA has no owner. */
  regs[0x800/4+old]=PLR_SID_VALID&0x7fffffffU;
  __asm__ volatile("dsb sy":::"memory");
  return PlrUsbRoutes(regs,NULL);
}
