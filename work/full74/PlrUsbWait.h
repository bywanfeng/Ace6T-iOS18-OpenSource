// SPDX-License-Identifier: BSD-2-Clause-Patent
// Included in the single BDS transport. Match ios-macan's poll cadence.
// Use the already validated PLR110 19.2 MHz counter for bounded waits.
// Do not allocate, arm, check and close an EFI timer for every USB block.
static UINT64 cableTicks(void) {
  UINT64 now;
  __asm__ volatile("isb; mrs %0,cntpct_el0":"=r"(now));
  return now;
}
static int cableProblem(Cable *c,EFI_STATUS status,UINT64 detail) {
  if(!c->error){
    c->error=status;
#ifdef PLR_PAINT
    if(PlrTraceValid() && PLR_TRACE->opening){
      PlrUsbRecord(PLR_U_FAIL,status);
      PlrMark(PLR_END,PLR_WARN);
      PlrSlowPoll(cableTicks(),0,0);
      PLR_TRACE->opening=0;
    }
    PlrTrace(0,c->open?0x28:(status==EFI_TIMEOUT?0x25:0x27),status,detail,c->pending,c->length);
    if(PlrTraceValid())PlrPaint(13,"USB ERR ",detail,0xffffa371);
#endif
  }
  return 0;
}
static int waitFor(Cable *c,UINTN ms,int cancelling) {
  const int opening=!c->open && !c->pending && !cancelling;
  UINT64 start=cableTicks(),deadline=ms*19200ULL;
  UINT64 last=0;
#ifdef PLR_PAINT
  UINT64 snapshot=750;
  UINTN visible=0;
#endif
  // Secondary cap also bounds the loop if the physical counter stops.
  for(UINTN loops=0;loops<ms*8192ULL;loops++) {
    Notice n={0};
    UINT64 size=0;
    UINT32 type=NoEvent;
#ifdef PLR_PAINT
    if(opening && !loops && PlrTraceValid()){
      UINT64 sp;
      __asm__ volatile("mov %0,sp":"=r"(sp)::"memory");
      PLR_TRACE->pollSp=sp;
      PLR_TRACE->irqAtStart=PLR_TRACE->ticks;
      PLR_TRACE->firstPoll=start;
      PLR_TRACE->opening=start;
      PlrMark(PLR_ENTER,PLR_OK);
    }
    if(opening && PlrTraceValid())PLR_TRACE->callBegan=cableTicks();
#endif
    EFI_STATUS st=c->usb->poll(&type,&size,&n);
#ifdef PLR_PAINT
    if(opening && PlrTraceValid()){
      PLR_TRACE->callBegan=0;
      PLR_TRACE->polled=loops+1;
      if(loops<3 || type!=NoEvent || (st!=EFI_SUCCESS && st!=EFI_NOT_READY))
        PlrUsbRecord(PLR_U_POLL,((UINT64)(loops+1)<<32)|((UINT64)(type&255)<<24)|(st&0xffffff));
      if((PLR_TRACE->seen&31)!=31)PlrPollMarks();
    }
    if(opening && !loops && PlrTraceValid()){
      PLR_TRACE->firstTicks=cableTicks()-start;
      PLR_TRACE->firstPoll=0;
      if(PLR_TRACE->seen&16)PlrMark(PLR_QUEUE,PLR_OK);
      PlrMark(PLR_OUT,(st==EFI_SUCCESS || st==EFI_NOT_READY)?PLR_OK:PLR_FAULT);
      if(PLR_TRACE->runError)return cableProblem(c,PLR_TRACE->runError,PLR_TRACE->runPair);
    }
#endif
    UINT64 elapsed=cableTicks()-start;
    if(st==EFI_NOT_READY){type=NoEvent;size=0;}
#ifdef PLR_PAINT
    if(opening && !loops)PlrTrace(0,0x26,st,(UINT64)type<<32|size,elapsed,0);
#endif
    if(st!=EFI_SUCCESS && st!=EFI_NOT_READY)return cableProblem(c,st,loops);
    if(size>sizeof(n))return cableProblem(c,EFI_BAD_BUFFER_SIZE,size);
    if(type!=NoEvent) {
      UINT64 detail=((UINT64)type<<56)|(size<<48)|(UINT32)n.raw[0];
      if(type==Notification)detail|=(UINT64)n.x.endpoint<<32;
      if(type==Oem && size==sizeof(OemData) && n.oem.context &&
         ((n.oem.id.Data1==0xbac6c8f2 && n.oem.length==4) ||
          (n.oem.id.Data1==0xd7fb3639 && n.oem.length==8))) {
        CONST UINT8 *p=n.oem.context;
        detail|=((UINT64)p[0]|(UINT64)p[1]<<8)<<32;
      }
#ifdef PLR_PAINT
      if(opening && PlrTraceValid()){
        PlrUsbRecord(PLR_U_NOTIFY,detail);
        if(type==Oem && !(PLR_TRACE->seen&32)){
          PLR_TRACE->seen|=32;
          PlrMark(PLR_OEM,PLR_OK);
        }
      }
      if(opening && last!=detail && PlrTraceValid()){
        if(!visible++)PLR_TRACE->firstNotice=detail;
        PLR_TRACE->lastNotice=detail;
      }
#endif
      last=detail;
    }
    if(type==Oem) {
      // EFIUsbDevice.h transfers Context ownership to us. Setup and
      // future OEM notifications do not constitute a failed enumeration.
      if(size!=sizeof(OemData) || !c->bs->FreePool)
        return cableProblem(c,EFI_PROTOCOL_ERROR,last);
      if(n.oem.context) {
        EFI_STATUS freed=c->bs->FreePool(n.oem.context);
        if(freed!=EFI_SUCCESS)return cableProblem(c,freed,last);
      } else if(n.oem.length)return cableProblem(c,EFI_PROTOCOL_ERROR,last);
    } else if(type==State) {
      if(size!=sizeof(UINT32) || n.state>Disconnected)return cableProblem(c,EFI_PROTOCOL_ERROR,last);
      if(n.state==Disconnected && !opening)return cableProblem(c,EFI_NO_MEDIA,last);
      if(n.state==Connected && opening)return 1;
    } else if(type==Notification) {
      if(size!=sizeof(Transfer))return cableProblem(c,EFI_PROTOCOL_ERROR,last);
      // Ignore only control traffic, which the firmware owns. A bulk
      // completion must still match the exact endpoint and DMA buffer.
      if(n.x.endpoint!=0 && n.x.endpoint!=0x80) {
        if(!matching(c,&n,size))return cableProblem(c,EFI_PROTOCOL_ERROR,last);
        if(n.x.status==Done || n.x.status==Cancelled || n.x.status==Error) {
          c->pending=0;
          if(cancelling || (n.x.status==Done && n.x.done==c->length))return 1;
          return cableProblem(c,EFI_DEVICE_ERROR,last);
        }
        if(n.x.status!=Active || n.x.done>c->length)return cableProblem(c,EFI_PROTOCOL_ERROR,last);
      }
    } else if(type!=NoEvent)return cableProblem(c,EFI_PROTOCOL_ERROR,last);
    if(elapsed>=deadline)break;
#ifdef PLR_PAINT
    if(opening && elapsed>=snapshot*19200ULL && PlrTraceValid()){
      snapshot=elapsed/19200ULL+1000;
      PlrSlowPoll(start+elapsed,0,0);
    }
#endif
  }
  return cableProblem(c,EFI_TIMEOUT,last);
}
