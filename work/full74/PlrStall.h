// SPDX-License-Identifier: BSD-2-Clause-Patent
// A single volatile observation during the synchronous first HandleEvent.
// No protocol calls, MMIO accesses or arbitrary backtrace from CoreStall.
STATIC VOID PlrStall(UINTN us,UINTN lr,UINTN fp) {
  volatile PLR_TRACE_DATA *q=PLR_TRACE;
  if(!PlrTraceValid() || q->stop)return;
  if(q->configBase && us==100){
    // Only the HS/UTMI path in the pinned UsbConfigDxe has the last two.
    switch(lr-q->configBase) {
      case 0x6a6c:q->hsSteps|=1;break;
      case 0x6a84:q->hsSteps|=2;break;
      case 0x6ac0:q->hsSteps|=4;break;
      case 0x6af4:q->hsSteps|=8;break;
    }
  }
  if(!q->firstPoll)return;
  UINT64 site=lr;
  // UsbfnDwc3Dxe +a7ec saves fp/lr and sets x29=sp in a 64-byte
  // frame. Read that one saved LR only inside the active poll stack.
  // If absent, retain the shared wait address without guessing.
  // CLANGPDB may place our frame record at sp+0x38 (8-byte aligned).
  // The caller itself sets x29 to its 16-byte aligned incoming SP.
  if(q->dwcBase && lr==q->dwcBase+0xa84c && us==10 &&
     !(fp&7) && fp<q->pollSp && q->pollSp-fp<=0x40000) {
    UINTN parent=*(volatile CONST UINTN *)fp;
    if(!(parent&15) && parent>fp && parent<q->pollSp &&
       q->pollSp-parent>=64 && parent-fp<=4096) {
      UINTN caller=((volatile CONST UINTN *)parent)[1];
      if(!(caller&3) && caller-q->dwcBase>=0x1000 && caller-q->dwcBase<0xa7ec)
        site=caller;
    }
  }
  q->stallCaller=site;
  q->stallUs=us;
  ++q->stalls;
  if(!q->firstSite)q->firstSite=site;
  q->lastSite=site;
}
