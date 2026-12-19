/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * One writer at application TPL. No USB work in an interrupt, assertion or
 * SerialPortWrite. The log channel never reads from a mass storage device.
 */
STATIC UINT64 EventSent, ByteSent, FrameSent, UsbSent, RxSent, RxBegan, RxEnded;
STATIC BOOLEAN StreamReady, CountSent;
/* One immutable slice of the serial ring per flush. A send can itself
 * emit debug text. Never read over an earlier slice while transmitting. */
STATIC UINT8 SerialSlice[PLR_SERIAL_SIZE];
STATIC int ReceiveWithDebug(VOID *owner,VOID *data,UINTN bytes) {
  __asm__ volatile("mrs %0,cntpct_el0":"=r"(RxBegan));
  int ok=PlrCableReceive(owner,data,bytes);
  __asm__ volatile("mrs %0,cntpct_el0":"=r"(RxEnded));
  if(ok && PlrTraceValid()){
    ++PLR_TRACE->rxBlocks;
    PLR_TRACE->rxBytes+=bytes;
  }
  return ok;
}
STATIC int FlushDebug(VOID *owner) {
  if (!StreamReady || !PlrTraceValid() || PLR_TRACE->stop) return 1;
  volatile PLR_TRACE_DATA *q=PLR_TRACE;
  UINT64 count=MIN(q->count,256),end=q->serial;
  if (end<ByteSent || count<EventSent || q->usbCount>PLR_USB_ROWS) return 0;
  UINT64 from=ByteSent;
  if (end-from>PLR_SERIAL_SIZE)from=end-PLR_SERIAL_SIZE;
  UINT64 limit=MIN(end,from+40*(65536-FrameSent));
  for(UINT64 i=from;i<limit;i++)SerialSlice[i-from]=q->text[i&(PLR_SERIAL_SIZE-1)];
  if(!CountSent || from!=ByteSent || limit!=end) {
    UINT64 info[8]={0x544e433831524c50ULL,q->nonce,from,end,count,q->usbCount,q->usbLost,q->dxeLost};
    if(!PlrCableSend(owner,info,sizeof(info)))return 0;
    CountSent=TRUE;
  }
  ByteSent=from;
  if(q->rxBlocks!=RxSent) {
    UINT64 ack[8]={0x4458523831524c50ULL,q->nonce,q->rxBlocks,q->rxBytes,RxBegan,RxEnded,0,0};
    if(!PlrCableSend(owner,ack,sizeof(ack)))return 0;
    RxSent=q->rxBlocks;
  }
  while(UsbSent<q->usbCount){
    volatile PLR_USB_ROW *e=q->usb+UsbSent;
    UINT64 raw[8]={0x324f493831524c50ULL,q->nonce,UsbSent,e->tick,e->kind,e->value,0,0};
    if(!PlrCableSend(owner,raw,sizeof(raw)))return 0;
    ++UsbSent;
  }
  while(EventSent<count){
    volatile PLR_EVENT *e=q->events+EventSent;
    UINT64 entry[8]={0x5456453831524c50ULL,q->nonce,EventSent,e->time,e->driver,e->code,e->status,e->pc};
    if(!PlrCableSend(owner,entry,sizeof(entry)))return 0;
    ++EventSent;
  }
  while(ByteSent<limit) {
    UINT64 size=MIN(40,limit-ByteSent);
    UINT64 row[8]={0x4742443831524c50ULL,q->nonce,FrameSent|(size<<32)};
    for(UINTN i=0;i<size;i++)((UINT8 *)(row+3))[i]=SerialSlice[ByteSent-from+i];
    if(!PlrCableSend(owner,row,sizeof(row)))return 0;
    ByteSent+=size;
    ++FrameSent;
  }
  ByteSent=end;
  return 1;
}
STATIC int SendWithDebug(VOID *owner,CONST VOID *data,UINTN bytes) {
  /* Complete the handshake first. Once the session is authenticated, send
   * new messages immediately before each stage, read request and end frame. */
  if(!FlushDebug(owner))return 0;
  return PlrCableSend(owner,data,bytes);
}
