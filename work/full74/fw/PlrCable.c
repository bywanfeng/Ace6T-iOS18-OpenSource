/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * QCOM USB Device adapter. Protocol layout follows work/ram/src/loader/efi.h.
 * One owner, one transfer at a time, independent vendor-allocated DMA buffers.
 * No fastboot parser, storage interfaces, device registers or initialization events.
 */
#include "PlrCable.h"
#define QCOM_USB_DEVICE_GUID {0xd9d9ce48,0x44b8,0x4f49,{0x8e,0x3e,0x2a,0x3b,0x92,0x7d,0xc6,0xc1}}
#define EP_IN 0x81
#define EP_OUT 0x01
#define ENUM_MS 14000u
#define XFER_MS 5000u
#define CANCEL_MS 250u
#define STEP_US 50u

typedef struct {
  UINT32 status;
  UINT8 endpoint;
  UINT64 done;
  VOID *buffer;
} Transfer;
typedef struct { EFI_GUID id; UINTN version, length; VOID *context; } OemData;
_Static_assert(sizeof(OemData)==40 && OFFSET_OF(OemData,context)==32,"QCOM OEM layout");
typedef union {
  OemData oem;
  UINT32 state;
  Transfer x;
  UINT64 raw[8];
} Notice;
typedef struct {
  const VOID *dev, **cfg, *ssdev, **sscfg, *qualifier, *bos;
  UINT8 count;
  const VOID **strings;
} Set;
typedef struct {
  UINT64 revision;
  EFI_STATUS (EFIAPI *start)(const VOID *,const VOID **,const VOID *,const VOID *,UINT8,const VOID **);
  EFI_STATUS (EFIAPI *send)(UINT8,UINT64,VOID *);
  EFI_STATUS (EFIAPI *poll)(UINT32 *,UINT64 *,Notice *);
  EFI_STATUS (EFIAPI *alloc)(UINT64,VOID **);
  EFI_STATUS (EFIAPI *release)(VOID *);
  EFI_STATUS (EFIAPI *stop)(VOID);
  EFI_STATUS (EFIAPI *abortXfer)(UINT8);
  VOID *stall;
  EFI_STATUS (EFIAPI *startEx)(Set *);
} Usb;
_Static_assert(sizeof(Transfer)==24 && sizeof(Notice)==64 && sizeof(Set)==64 && sizeof(Usb)==80,"QCOM arm64 layout");
_Static_assert(OFFSET_OF(Transfer,done)==8 && OFFSET_OF(Transfer,buffer)==16 &&
               OFFSET_OF(Usb,startEx)==72 && OFFSET_OF(Set,strings)==56,"QCOM field offsets");
enum { NoEvent, State, Notification, Oem };
enum { Active, Done, Cancelled, Error };
enum { Connected, Disconnected };
#define ID_BYTES PLR_CABLE_VID&255,PLR_CABLE_VID>>8,PLR_CABLE_PID&255,PLR_CABLE_PID>>8
static const UINT8 dev[]={18,1,0x10,2,0,0,0,64,ID_BYTES,0,1,1,2,0,1};
#define INTERFACE 9,4,0,0,2,0xff,0x55,0x18,3
static const UINT8 hs[]={9,2,32,0,1,1,0,0x80,50,INTERFACE,
   7,5,EP_IN,2,0,2,0,7,5,EP_OUT,2,0,2,0};
static const UINT8 qual[]={10,6,0,2,0,0,0,64,1,0};
static const UINT8 bos[]={5,15,12,0,1,7,16,2,0,0,0,0};
static const UINT8 lang[]={4,3,9,4};
static const UINT8 vendor[]={14,3,'U',0,'n',0,'i',0,'X',0,'N',0,'U',0};
static const UINT8 product[]={28,3,'P',0,'L',0,'R',0,'1',0,'1',0,'0',0,' ',0,'U',0,'n',0,'i',0,'X',0,'N',0,'U',0};
static const VOID *strings[]={lang,vendor,product,product};
static const VOID *cfg[]={hs};
static EFI_GUID id=QCOM_USB_DEVICE_GUID;

typedef struct {
  EFI_BOOT_SERVICES *bs;
  Usb *usb;
  VOID *rx, *tx;
  UINT8 pending;
  UINT8 claimed, open, started, closed, fault, dirty;
  UINTN length;
  EFI_STATUS error;
} Cable;
static Cable cable;

#include <Library/BaseMemoryLib.h>
static int matching(Cable *c,const Notice *n,UINT64 size) {
  return size>=sizeof(Transfer) && size<=sizeof(Notice) && c->pending &&
    n->x.endpoint==c->pending && n->x.buffer==(c->pending==EP_IN?c->tx:c->rx);
}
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
/* EFIUsbDevice.h (Mu-Silicium 08427148): Stop is the last protocol call.
 * Only return buffers after a terminal completion and known ownership. */
static int shut(Cable *c) {
  c->open=0;
  c->closed=1;
  if(c->pending) {
    if(c->usb->abortXfer(c->pending)==EFI_SUCCESS) (void)waitFor(c,CANCEL_MS,1);
  }
  if(c->pending) c->dirty=1;
  if(!c->dirty) {
    if(c->rx) {
      if(c->usb->release(c->rx)==EFI_SUCCESS) c->rx=NULL;
      else c->dirty=1;
    }
    if(c->tx) {
      if(c->usb->release(c->tx)==EFI_SUCCESS) c->tx=NULL;
      else c->dirty=1;
    }
  }
  if(c->started) {
    if(c->usb->stop()!=EFI_SUCCESS) c->dirty=1;
    c->started=0;
    c->usb=NULL;
  }
  return !c->dirty;
}
static int fail(Cable *c) {
  c->fault=1;
  (void)shut(c);
  return 0;
}
static int disjoint(const VOID *a,UINTN na,const VOID *b,UINTN nb) {
  UINTN x=(UINTN)a, y=(UINTN)b;
  return a && b && x<=MAX_UINTN-na && y<=MAX_UINTN-nb && (x+na<=y || y+nb<=x);
}
void *PlrCableOpen(EFI_BOOT_SERVICES *bs) {
  Cable *c=&cable;
  if(c->claimed || !bs || !bs->LocateProtocol || !bs->CreateEvent || !bs->SetTimer ||
     !bs->CheckEvent || !bs->CloseEvent || !bs->Stall) return NULL;
  c->claimed=1; c->bs=bs;
  if(bs->LocateProtocol(&id,NULL,(VOID **)&c->usb)!=EFI_SUCCESS || !c->usb) return NULL;
  Usb *p=c->usb;
  if(!p->start || !p->alloc || !p->release || !p->send || !p->poll || !p->abortXfer || !p->stop) return NULL;
  /* A rejected start confers no ownership over a pre-existing session. */
  if(p->start(dev,cfg,qual,bos,4,strings)!=EFI_SUCCESS) return NULL;
  c->started=1;
  VOID *buf=NULL;
  if(p->alloc(PLR_CABLE_MAX,&buf)!=EFI_SUCCESS || !buf) goto failed;
  c->rx=buf;
  buf=NULL;
  if(p->alloc(PLR_CABLE_MAX,&buf)!=EFI_SUCCESS || !buf) goto failed;
  c->tx=buf;
  if(!disjoint(c->rx,PLR_CABLE_MAX,c->tx,PLR_CABLE_MAX)) { c->dirty=1;goto failed; }
  if((UINTN)c->rx>0x100000000ULL-PLR_CABLE_MAX ||
     (UINTN)c->tx>0x100000000ULL-PLR_CABLE_MAX)goto failed;
  if(!waitFor(c,ENUM_MS,0)) goto failed;
  c->open=1;
  return c;
failed:
  (void)fail(c);
  return NULL;
}
static int transfer(void *opaque,UINT8 ep,VOID *data,UINTN n) {
  Cable *c=&cable;
  if(opaque!=c || !c->open || c->pending || c->closed) return 0;
  if(!n || n>PLR_CABLE_MAX || !disjoint(data,n,c->rx,PLR_CABLE_MAX) ||
     !disjoint(data,n,c->tx,PLR_CABLE_MAX) || !disjoint(data,n,c,sizeof(*c))) return fail(c);
  VOID *buf=ep==EP_IN?c->tx:c->rx;
  if(ep==EP_IN) CopyMem(buf,data,n);
  c->pending=ep; c->length=n;
  if(c->usb->send(ep,n,buf)!=EFI_SUCCESS || !waitFor(c,XFER_MS,0)) return fail(c);
  if(ep==EP_OUT) CopyMem(data,buf,n);
  return 1;
}
int PlrCableSend(void *context,const void *data,UINTN len) {
  return transfer(context,EP_IN,(VOID *)data,len);
}
int PlrCableReceive(void *context,void *data,UINTN len) {
  return transfer(context,EP_OUT,data,len);
}
int PlrCableClose(void *context) {
  Cable *c=&cable;
  if(context!=c || !c->open || c->closed || c->fault || c->pending) return 0;
  return shut(c);
}

int PlrCableBuffers(void *context,UINT64 *rx,UINT64 *tx) {
  Cable *c=&cable;
  if(context!=c || !rx || !tx || !c->open || c->closed || c->fault || c->pending)return 0;
  *rx=(UINTN)c->rx;*tx=(UINTN)c->tx;return 1;
}
