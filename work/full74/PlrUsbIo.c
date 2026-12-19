/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * C.11 UsbfnDwc3Dxe IoLib debug filters, for the temporary PLR110 FV.
 * The passed Value belongs to IoLib. Never dereference Address, read the
 * uninitialized BeforeRead result or substitute any controller operation.
 * Both Before calls return TRUE. Only PlrRunEp0 changes controller ordering.
 */
typedef unsigned long long UINT64;
typedef unsigned long long UINTN;
typedef unsigned int UINT32;
typedef unsigned char UINT8;
#define CONST const
#define OFFSET_OF __builtin_offsetof
#define PLR_IO_ONLY
#include "PlrTrace.h"


// Private C.11 driver entry points, bound by the linker to the pinned PE.
extern UINT32 C11Read(UINTN reg);
extern UINT32 C11Write(UINTN reg,UINT32 value);
extern UINT32 C11Wait(UINT32 reg,UINT32 mask,UINT32 set,UINT32 usec);
extern UINT64 C11Ep0(void *controller);
extern void C11Attach(void *controller,UINT32 connected);
extern UINT64 C11Setup(void *controller,const UINT8 *packet,UINT8 *data,UINT32 *direction);

/* Preserve the controller's original event load and destination. X12 is
 * unconditionally reloaded at +A374. This copies the word C.11 just read,
 * without a second DMA read, register access, or call on the hot path. */
__asm__(".text\n.global PlrRingCopy\nPlrRingCopy:\n"
        "str w11,[x19]\nmovz x12,#0xa813,lsl #16\nmovk x12,#0x39e0\n"
        "str w11,[x12]\nb C11Continue\n");

/* The active message queue is filled before the first poll can return.
 * Record both sides. Do not follow list links or change the result. */
void PlrAttach(void *controller,UINT32 connected) {
  if(PLR_TRACE->opening)PlrUsbRecord(PLR_U_ATTACH,connected);
  C11Attach(controller,connected);
  if(PLR_TRACE->opening){
    PlrUsbRecord(PLR_U_ACK,0x100ULL|connected);
    PLR_TRACE->seen|=16;
  }
}
UINT64 PlrSetup(void *controller,const UINT8 *packet,UINT8 *data,UINT32 *direction) {
  /* At +7090 the driver verified this was an 8-byte control transfer
   * into its own setup buffer. Never capture payload bytes. */
  if(PLR_TRACE->opening && packet && !((UINTN)packet&7) &&
     (UINTN)packet>=0xbbd40000 && (UINTN)packet<=0xc223fff8){
    UINT64 v=*(const volatile UINT64 *)packet;
    ++PLR_TRACE->setupCount;
    PLR_TRACE->setupBytes=v;
    PlrUsbRecord(PLR_U_SETUP,v);
  }
  return C11Setup(controller,packet,data,direction);
}

// dd6ff5789613ddd3: C704.RUN_STOP=0, C70C.DEVCTRLHLT=1 at the first
// STARTTRANSFER. Adapt the ordering in ios-mh2lm 0114. At +3eec the event
// buffer, EP0 OUT/IN resources, rings and DALEPENA are already installed.
// The C.11 initializer can now observe RUN and set CMDIOC itself.
UINT64 PlrRunEp0(void *controller) {
  const UINT32 ctl=0x0a60c704, sts=0x0a60c70c;
  const UINT32 run=1u<<31, halted=1u<<22, notReady=1u<<29;
  if(*(const UINT64 *)((UINT8 *)controller+0x1e0)!=0xa600000ULL)
    return PLR_TRACE->runError=0x8000000000000003ULL;
  UINT32 old=C11Read(ctl);
  if(old & (run|(1u<<30)))return PLR_TRACE->runError=0x8000000000000006ULL;
  __asm__ volatile("dsb sy":::"memory");
  C11Write(ctl,old|run);
  PlrUsbRecord(PLR_U_OPEN,old|run);
  UINT64 rc=0x8000000000000012ULL;
  if(!C11Wait(sts,halted,0,100000)) {
    UINT32 dctl=C11Read(ctl),dsts=C11Read(sts);
    PLR_TRACE->runPair=((UINT64)dctl<<32)|dsts;
    if((dctl&run) && !(dsts&(halted|notReady))) {
      PlrUsbRecord(PLR_U_BUS,PLR_TRACE->runPair);
      rc=C11Ep0(controller);
      PLR_TRACE->ep0Result=rc;
      // +6AAC returns success even if the callback logs an error. Require
      // an actual C80C read with CMDACT clear before marking the command.
      UINT64 reply=PLR_TRACE->commandResult;
      PlrUsbRecord(PLR_U_EP0,reply);
    }
  }
  if(rc>>63) {
    C11Write(ctl,C11Read(ctl)&~run);
    C11Wait(sts,halted,1,100000);
    PLR_TRACE->runError=rc;
  }
  return rc;
}

__attribute__((section(".text.entry")))
UINT32 PlrUsbIo(UINTN width,UINTN address,const UINT32 *value) {
  volatile PLR_TRACE_DATA *q=PLR_TRACE;
  if(width!=2 || !PlrTraceValid() || !q->opening || q->stop ||
     !q->dwcBase || q->epRings!=2 || address-0xa600000ULL>0xd938)return 1;
  UINTN call=(UINTN)__builtin_return_address(0)-q->dwcBase;
  if(call!=0xbea8 && call!=0xbec8 && call!=0xbf20 && call!=0xbf40)return 1;
  UINT32 write=(call>=0xbf20),after=(call==0xbec8 || call==0xbf40);
  UINT32 reg=(UINT32)address&65535;
  UINT32 data=(write || after)?*value:0;
  UINT64 tag=((UINT64)reg<<32)|((UINT64)write<<48);
  // activeIo always reflects the latest filter, including a repeated read
  // in progress. Only the bounded history merges consecutive polling reads.
  UINT64 record=tag|((UINT64)after<<49)|data;
  q->activeIo=record;
  UINT64 n=q->mmioCount;
  if(!after) {
    ++q->ioSequence;
    if(write || !n || q->mmioLast!=tag) {
      q->mmioLast=tag;
      q->mmioCount=++n;
    }
  }
  if(!n || tag!=q->mmioLast)return 1;
  q->mmio[(n-1)%10]=record;
  if(after && reg==0xc40c && (data&0xfffc)){
    if(write) {
      q->evtAck+=data&0xfffc;
      PlrUsbRecord(PLR_U_RING,((UINT64)data<<32)|(UINT32)q->ringWord);
    }
    else if(!q->evtBytes)q->evtBytes=data&0xfffc;
  }
  if(after && reg==0xc700) {
    q->dcfg=data;
    if(write)PlrUsbRecord(PLR_U_DCFG,data);
  }
  if(after && write && (reg==0xc80c || reg==0xc81c)){
    ++q->ctrlCount;
    PlrUsbRecord(PLR_U_CTRL,tag|data);
  }
  if(after && !write && reg==0xc80c && q->commandState==2) {
    q->commandResult=((q->commandResult+0x100000000ULL)&0xffffffff00000000ULL)|data;
    if(!(data&0x400))q->commandState=3;
  }
  if(!write || reg!=0xc80c || (data&0x40f)!=0x406)return 1;
  if(!after && !q->commandState) {
    UINTN page=q->dmaPage[1];
    if(q->dmaCount==3 && page>=0xbbd40000 && page<=0xc223f000 &&
       !(page&4095) && n>=3 && q->mmio[(n-3)%10]==(0x3c80400000000ULL|page)) {
      // Only the just-allocated OUT ring. No dereference of the data pointer.
      const volatile UINT64 *trb=(const volatile UINT64 *)page;
      q->setupBuffer=trb[0];q->setupTrb=trb[1];
    }
    q->commandState=1;
  } else if(after && q->commandState==1) {
    q->commandState=2;
  }
  return 1;
}
