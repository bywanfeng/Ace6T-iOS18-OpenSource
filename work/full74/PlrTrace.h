/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Private volatile page within the direct ARM64 Image. No reserved partition,
 * previous firmware pointers, persistent variables or files on the target.
 */
#pragma once
#define PLR_TRACE_ID 0x3247424438344c50ULL
#define PLR_TRACE ((volatile PLR_TRACE_DATA *)(UINTN)0xa8110000ULL)
#define PLR_SAVE ((CONST volatile UINT64 *)(UINTN)0xa8100000ULL)
#define PLR_SERIAL_SIZE (128*1024)
#define PLR_USB_ROWS 2048U
typedef struct {UINT64 tick,kind,value;} PLR_USB_ROW;
enum {
  PLR_U_POLL=1, PLR_U_NOTIFY, PLR_U_EP0, PLR_U_RING, PLR_U_SETUP, PLR_U_DCFG,
  PLR_U_CTRL, PLR_U_ATTACH, PLR_U_RX, PLR_U_WC, PLR_U_FAIL, PLR_U_COUNTS,
  PLR_U_OPEN, PLR_U_PACKET, PLR_U_ACK, PLR_U_BUS
};
typedef struct {UINT64 time,driver,code,status,pc,esr,far;} PLR_EVENT;
typedef struct {
  UINT64 magic,nonce,count,serial,stop,driver,busy;
  PLR_EVENT events[256];
  UINT8 text[PLR_SERIAL_SIZE];
  UINT64 firstPoll,stallCaller,stallUs,stalls,ticks,nextWaitPrint,usbPhase;
  UINT64 configBase,dwcBase,hsSteps,policy,pollSp,firstSite,lastSite,dmaCount;
  UINT64 mailboxBase,mailboxStatus,dmaPage[3],epRings;
  UINT64 mmioCount,mmioLast,mmio[10];
  UINT64 runPair,runError,setupBuffer,setupTrb;
  UINT64 activeIo,ioSequence,commandState,ep0Result;
  UINT64 opening,irqAtStart,polled,firstNotice,lastNotice,wcError;
  UINT64 evtBytes,evtAck,dcfg,firstTicks;
  UINT64 commandResult,callBegan;
  UINT64 ringWord,usbCount,usbLost,setupPage,setupBytes;
  UINT64 seen,ctrlCount,setupCount,rxBlocks,rxBytes,compactPanel;
  PLR_USB_ROW usb[PLR_USB_ROWS];
  UINT64 dxeLost;
  UINT64 usbPrior,usbOccupied[4];
} PLR_TRACE_DATA;
_Static_assert(sizeof(PLR_TRACE_DATA)<=0x30000,"prelude clears the trace including USB samples");
_Static_assert(0xa8110000ULL+0x30000<=0xa8200000ULL,"private DTB is disjoint");
_Static_assert(OFFSET_OF(PLR_TRACE_DATA,text)==14392,"early log offset");
_Static_assert(OFFSET_OF(PLR_TRACE_DATA,ringWord)==0x239e0,"pinned C.11 event copy");
/* Sole producer during opening is the foreground polling thread. The IRQ,
 * serial shim and bulk debug writer must not log their own activity here. */
static __attribute__((noinline,unused)) void PlrUsbRecord(UINT64 kind,UINT64 value) {
  volatile PLR_TRACE_DATA *q=PLR_TRACE;
  UINT64 n=q->usbCount,now;
  if(n>=PLR_USB_ROWS){++q->usbLost;return;}
  __asm__ volatile("mrs %0,cntpct_el0":"=r"(now));
  q->usb[n].tick=now;
  q->usb[n].kind=kind;
  q->usb[n].value=value;
  q->usbCount=n+1;
  /* When the cable is the failing component, a small independent record
   * must remain visible. Each of the first 32 records marks exactly one
   * cell in its pre-labelled column. No font rasterization, no barrier or
   * device read in this path. Coordinates use the verified PLR110 mode. */
  if(n<32 && q->compactPanel==1 && kind>=1 && kind<=16){
    volatile UINT32 *px=(volatile UINT32 *)(UINTN)0xfc800000ULL+
        (1294+9*n)*1272+126+kind*60;
    for(UINTN i=0;i<5;i++)
      for(UINTN j=0;j<12;j++)px[1272*i+j]=0xff82ee94;
  }
}
static inline int PlrTraceValid(void) {
  return PLR_TRACE->magic==PLR_TRACE_ID && PLR_TRACE->nonce==PLR_SAVE[59] && PLR_SAVE[59]!=0;
}
// Draw at poll boundaries, not in C.11 IoLib. A missing stamp alone proves nothing.
enum {PLR_ENTER,PLR_EP0,PLR_QUEUE,PLR_OUT,PLR_OEM,PLR_EVT_MARK,PLR_REQ,PLR_ADDRESS,PLR_IRQ,PLR_END};
#define PLR_OK 0xff82ee94U
#define PLR_WARN 0xffffb54aU
#define PLR_FAULT 0xffff5544U
static inline void PlrMark(UINTN col,UINT32 color) {
  if(col>PLR_END || PLR_SAVE[42]!=31 || PLR_SAVE[116]!=0xfc800000ULL ||
     PLR_SAVE[117]!=0x2b00000 || (PLR_SAVE[118]&3)!=3)return;
  volatile UINT32 *fb=(volatile UINT32 *)(UINTN)0xfc800000ULL+178+col*96;
  for(UINTN r=0;r<6;r++)
    for(UINTN x=0;x<20;x++)fb[(458+r)*1272+x]=color;
  __asm__ volatile("dsb st":::"memory");
}
#ifndef PLR_IO_ONLY
#ifdef PLR_PAINT
#include <PlrDiagFont.h>
/* Same macan mode as ios-macan, only after live SEC and reserved-splash
 * checks pass. Absence of visible scanout never prevents USB. */
static inline void PlrRender(UINTN top,UINTN cells,CONST CHAR8 *label,UINTN scale,UINT32 color) {
  if(top>2400 || !scale || scale>6 || cells*scale*6>1080 || PLR_SAVE[42]!=31 || PLR_SAVE[116]!=0xfc800000ULL ||
     PLR_SAVE[117]!=0x2b00000 || (PLR_SAVE[118]&3)!=3)return;
  static CONST UINT64 glyphs[]=GLYPH_FONT;
  volatile UINT32 *fb=(volatile UINT32 *)(UINTN)(0xfc800000ULL+top*1272*4);
  for(UINTN x=0;x<cells;x++){
    UINT8 c=label[x];
    if(c<32 || c>126)c=' ';
    UINT64 glyph=glyphs[c-32];
    for(UINTN y=0;y<12;y++){
      UINT32 bits=(y<6?(glyph>>32):glyph)>>((y%6)*5);
      for(UINTN j=0;j<6;j++){
        UINT32 pixel=j<5 && (bits&(1U<<j))?color:0xff061323;
        for(UINTN dy=0;dy<scale;dy++) for(UINTN dx=0;dx<scale;dx++)
          fb[1272*(y*scale+dy)+(1272-cells*6*scale)/2+x*6*scale+j*scale+dx]=pixel;
      }
    }
  }
  __asm__ volatile("dsb sy":::"memory");
}
static inline void PlrPaint(UINTN row,CONST CHAR8 *label,UINT64 value,UINT32 color) {
  CHAR8 line[24];
  for(UINTN x=0;x<24;x++)line[x]=x<8?label[x]:"0123456789ABCDEF"[(value>>(4*(23-x)))&15];
  if(row<=6)PlrRender(480+row*90,24,line,6,color);
  if(row==7)PlrRender(330,24,line,5,color);
  if(row==8)PlrRender(245,24,line,5,color);
  if(row==9)PlrRender(2120,24,line,5,color);
  if(row==10)PlrRender(2190,24,line,5,color);
  if(row==11)PlrRender(2260,24,line,5,color);
  if(row==12)PlrRender(2040,24,line,5,color);
  if(row==13)PlrRender(1175,24,line,5,color);
  __asm__ volatile("dsb sy":::"memory");
}
static inline void PlrBlank(UINTN first,UINTN limit) {
  if(first>=limit || limit>2400 || PLR_SAVE[42]!=31 || PLR_SAVE[116]!=0xfc800000ULL ||
     PLR_SAVE[117]!=0x2b00000ULL || (PLR_SAVE[118]&3)!=3)return;
  volatile UINT32 *pixels=(volatile UINT32 *)(UINTN)0xfc800000ULL;
  for(UINTN i=1272*first;i<1272*limit;++i)pixels[i]=0xff061323;
  __asm__ volatile("dsb sy":::"memory");
}
// Addresses recorded at DXE entry, no protocol lookup from the IRQ.
static inline UINT64 PlrOrigin(UINT64 address) {
  volatile PLR_TRACE_DATA *q=PLR_TRACE;
  for(UINTN i=q->count>256?256:q->count;i>0;--i) {
    volatile PLR_EVENT *e=q->events+i-1;
    if(e->code==1 && e->pc && address>=e->pc && address-e->pc<e->esr)
      return (e->driver<<32)|(UINT32)(address-e->pc);
  }
  return address;
}
static inline void PlrLegend(void) {
  PlrBlank(1150,2010);
  CONST CHAR8 labels[]="ENT EP0 QUE OUT OEM EVT REQ ADR IRQ END ";
  PlrRender(404,sizeof(labels)-1,labels,4,0xffb7cadb);
  for(UINTN c=0;c<=PLR_END;c++)PlrMark(c,0xff35465c);
  if(PLR_SAVE[42]==31 && PLR_SAVE[116]==0xfc800000ULL &&
     PLR_SAVE[117]==0x2b00000 && (PLR_SAVE[118]&3)==3) {
    CONST CHAR8 cols[]="POLL NOTE  EP0  EVT  REQ ADDR  CMD  QUE   RX   WC  ERR  CNT  RUN  BUF  RET  RDY ";
    PlrRender(1250,sizeof(cols)-1,cols,2,0xff85bdde);
    PLR_TRACE->compactPanel=1;
  }
}
static inline void PlrPollMarks(void) {
  volatile PLR_TRACE_DATA *q=PLR_TRACE;
  UINT64 reply=q->commandResult;
  if(!(q->seen&1) && (reply>>32)){
    q->seen|=1;
    PlrMark(PLR_EP0,(q->ep0Result>>63 || (reply&0xf000))?PLR_FAULT:
            (reply&0x400)?PLR_WARN:PLR_OK);
  }
  if(!(q->seen&2) && q->evtAck){q->seen|=2;PlrMark(PLR_EVT_MARK,PLR_OK);}
  if(!(q->seen&4) && q->setupCount){q->seen|=4;PlrMark(PLR_REQ,PLR_OK);}
  if(!(q->seen&8) && (q->dcfg&0x3f8)){q->seen|=8;PlrMark(PLR_ADDRESS,PLR_OK);}
}
// Only used after a slow poll or on an error. Read trace state, never the
// controller, and show the latest before/after pair even for repeated reads.
static inline void PlrSlowPoll(UINT64 now,UINT64 pc,UINT64 lr) {
  volatile PLR_TRACE_DATA *q=PLR_TRACE;
  if(!q->opening || q->busy || q->stop || now<q->opening)return;
  q->busy=1;
  PlrPollMarks();
  UINT64 io=q->activeIo;
  UINT64 elapsed=(now-q->opening)/19200;
  PlrPaint(1,"MS POLL ",(elapsed<<32)|(UINT32)q->polled,0xffb7cadb);
  if(pc) {
    PlrPaint(2,"IRQ PC  ",PlrOrigin(pc),0xff52dbff);
    PlrPaint(3,"IRQ LR  ",PlrOrigin(lr),0xff52dbff);
  }
  PlrPaint(4,(io>>49)&1?"IO DONE ":"IO IN   ",io,(io>>49)&1?PLR_OK:PLR_WARN);
  PlrPaint(5,"IO IRQ  ",(q->ioSequence<<32)|(UINT32)(q->ticks-q->irqAtStart),0xffefcf92);
  PlrPaint(6,q->wcError?"WC ERROR":"EVT ADDR",q->wcError?q->wcError:
           ((q->evtBytes&65535)<<48)|((q->evtAck&65535)<<32)|(UINT32)q->dcfg,0xffefcf92);
  PlrPaint(10,"TRB CTRL",q->setupTrb,0xffefcf92);
  PlrPaint(11,"WAIT US ",(q->stallCaller?((q->stallCaller-q->dwcBase)&0xffff)<<48:0) |
           ((q->stalls&65535)<<32)|(UINT32)q->stallUs,0xffefcf92);
  PlrPaint(12,"CMD RSP ",q->commandResult,0xffefcf92);
  PlrRender(1590,28,"DEVICE USB EVENTS  TICKS HEX",3,0xff85bdde);
  for(UINTN i=0;i<9 && i<q->usbCount;i++){
    UINTN index=q->usbCount>9?q->usbCount-9+i:i;
    volatile PLR_USB_ROW *e=&q->usb[index];
    CHAR8 line[34]="00 00000000 0000 0000000000000000";
    for(UINTN j=0;j<16;j++){
      if(j<2)line[1-j]="0123456789ABCDEF"[(index>>(4*j))&15];
      if(j<8)line[10-j]="0123456789ABCDEF"[((e->tick-q->opening)>>(4*j))&15];
      if(j<4)line[15-j]="0123456789ABCDEF"[(e->kind>>(4*j))&15];
      line[32-j]="0123456789ABCDEF"[(e->value>>(4*j))&15];
    }
    PlrRender(1636+42*i,33,line,3,0xffb7cadb);
  }
  q->busy=0;
}
#endif
static inline void PlrTrace(UINT64 id,UINT64 code,UINT64 status,UINT64 pc,UINT64 esr,UINT64 far) {
  volatile PLR_TRACE_DATA *q=PLR_TRACE;
  if(!PlrTraceValid() || q->stop)return;
  UINT64 now;
  __asm__ volatile("isb; mrs %0,cntpct_el0":"=r"(now));
  if(id)q->driver=id;
  if(code==1 && id==0xcd823a4d)q->configBase=esr>=0x157a5?pc:0;
  if(code==2 && id==0xcd823a4d && (status>>63))q->configBase=0;
  if(code==1 && id==0x94f8a6a7 && esr>0xe664)q->dwcBase=pc;
  if(code==1 && id==0x41ebb6a6)q->mailboxStatus=MAX_UINT64;
  if(code==1 && id==0xe3095547 && esr>0x4438)q->mailboxBase=pc;
  if(code==2 && (id==0x41ebb6a6 || id==0x4b4973ee || id==0xe3095547)){
    UINTN shift=id==0x41ebb6a6?48:id==0x4b4973ee?32:0;
    q->mailboxStatus=(q->mailboxStatus&~(0xffffULL<<shift))|((status&0xffffULL)<<shift);
  }
  if(code==0x3d)q->mailboxStatus=(q->mailboxStatus&~0xffff0000ULL)|((status&0xffffULL)<<16);
  if(code==0x3b)q->policy=status;
  if(q->count<256){
    volatile PLR_EVENT *r=&q->events[q->count++];
    r->time=now;r->driver=q->driver;r->code=code;r->status=status;r->pc=pc;r->esr=esr;r->far=far;
    __asm__ volatile("dsb sy":::"memory");
  } else ++q->dxeLost;
#ifdef PLR_PAINT
  if(q->busy || (q->opening && code!=0x33 && code!=0xee))return;
  q->busy=1;
  if(code==1 && id==0x80cf7257)PlrBlank(180,2240);
  if(code==0x10) {
    q->usbPhase=1;
    PlrBlank(200,1150);
    PlrRender(1105,sizeof("RECENT FIRMWARE OUTPUT")-1,"RECENT FIRMWARE OUTPUT",3,0xff85bdde);
    PlrRender(1464,sizeof("WARNINGS BY DRIVER")-1,"WARNINGS BY DRIVER",3,0xff85bdde);
    PlrPaint(0,"SCM MBOX",q->mailboxStatus,q->mailboxStatus?0xffffa371:0xff82ee94);
  }
  if((code==1 && id==0x80cf7257) || code==0x33 || code==0xee || code==0x10)
    PlrPaint(7,"BOOT ID ",q->nonce,0xff52dbff);
  if(code>=0x10 && code<=0x2f) {
    CHAR8 phase[]="USB 00                  ";
    phase[4]="0123456789ABCDEF"[(code>>4)&15];
    phase[5]="0123456789ABCDEF"[code&15];
    CONST CHAR8 *what=code==0x10?"Init":code==0x11?"Init returned":
        code==0x21?"Find protocol":code==0x22?"Start returned":
        code==0x23?"HandleEvent IN":code==0x26?"HandleEvent OUT":
        code==0x24?"Connected":code==0x12?"Host handshake":
        code==0x25?"Timeout":code==0x27?"Event error":"Transfer error";
    for(UINTN i=0;what[i] && i<17;++i)phase[7+i]=what[i];
    PlrRender(245,24,phase,6,status?0xffffa371:0xff82ee94);
  }
  if(!q->usbPhase && (code==1 || code==2 || code>=0x10))
    PlrPaint(0,"DXE ID  ",(code<<32)|(q->driver&0xffffffffULL),code==1?0xff52dbff:0xff82ee94);
  if(code==1) PlrRender(570,24,"STATUS  RUNNING         ",6,0xff52dbff);
  if(!q->usbPhase && (code==2 || code>=0x10))PlrPaint(1,"STATUS  ",status,status?0xffffbb56:0xff82ee94);
  if(q->usbPhase && status && code!=0xe1 && !(code>=0x40 && code<=0x43))PlrPaint(1,"ERROR   ",status,0xffffbb56);
  if(q->usbPhase && code==0xe1)PlrPaint(0,"RETURN  ",status,0xffffbb56);
  if(code==2 && (status>>63)){
    PlrPaint(5,"ERR DXE ",q->driver,0xffffba61);
    PlrPaint(6,"RETURN  ",status,0xffffba61);
  }
  if(code==0xee) {
    PlrPaint(2,"PC      ",pc,0xffff6448);
    PlrPaint(3,"ESR     ",esr,0xffff6448);
    PlrPaint(4,"FAR     ",far,0xffff6448);
  }
  q->busy=0;
#endif
}
#endif
