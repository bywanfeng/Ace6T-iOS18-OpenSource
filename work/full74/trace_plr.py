# Loaded at the end of the Mu overlay. Use the stock pin for all deltas.
from cable import D,W,F,put,replace,cut,src
from hashlib import sha256
U=D/'uefi/mu'
O=W/'mu-order/uefi/mu'
# The caller offsets below apply only to the measured C.11 PEs.
for name,digest in [
    ('MailboxDxe','0ea207b27343b285581c53b314392ad1b3001075bafe4f54cde2892626201ded'),
    ('UsbConfigDxe','3a797d3fe3d447c28eab01c29db8d60b8f4fdd892d4bd2e99a3300e615d6215c'),
    ('UsbfnDwc3Dxe','d4004fd58d77707dc5d665f0cfb508cd7ac6e74b04dd2dd5b0da42a4f0fa9fe0')]:
    pe=U/'Binaries/PLR110-C11'/(name+'.efi')
    if sha256(pe.read_bytes()).hexdigest()!=digest:raise ValueError('unknown C.11 driver '+name)
P='Platforms/OnePlus/macanPkg/'
pkg='Mu_Basecore/MdePkg/'
inc=pkg+'Include/'
put(U/inc/'PlrTrace.h',(D/'PlrTrace.h').read_text())
put(U/inc/'PlrUsbSid.h',(D/'PlrUsbSid.h').read_text())
put(U/inc/'PlrDiagFont.h',src('board/pinned/DarwinBoot/DarwinBootPkg/Driver/DiagFont.h'))
# D784's PLR18END precedes EBS. The last USB heading stayed on screen
# through exit callbacks. Use the verified framebuffer and no boot services.
core='Mu_Basecore/MdeModulePkg/Core/Dxe/'
def exit_source(name):
    return replace((O/core/name).read_text(),'#include "DxeMain.h"',
                   '#include "DxeMain.h"\n#define PLR_PAINT\n#include <PlrTrace.h>')
main='DxeMain/DxeMain.c'
s=exit_source(main)
s=replace(s,'  gMemoryMapTerminated = TRUE;', '''  gMemoryMapTerminated = TRUE;
  if (PlrTraceValid() && PLR_TRACE->usbPhase)
    PlrPaint(8,"EBS MAP ",MapKey,PLR_OK);''')
s=replace(s,'  gRuntime->AtRuntime = TRUE;', '''  gRuntime->AtRuntime = TRUE;
  if (PlrTraceValid() && PLR_TRACE->usbPhase)
    PlrPaint(8,"EBS LAST",Status,PLR_OK);''')
put(U/core/main,s)
event='Event/Event.c'
s=exit_source(event)
notify='    Event->NotifyFunction (Event, Event->NotifyContext);'
s=replace(s,notify,'''    // A callback may free its own event. Save the site before dispatch.
    BOOLEAN PlrExit = Event->Type == EVT_SIGNAL_EXIT_BOOT_SERVICES &&
                      PlrTraceValid() && PLR_TRACE->usbPhase;
    UINT64 PlrSite = 0;
    if (PlrExit) {
      PlrSite = PlrOrigin((UINTN)Event->NotifyFunction);
      PlrPaint(1,"EXIT IN ",PlrSite,PLR_WARN);
    }
'''+notify+'''
    if (PlrExit) PlrPaint(1,"EXIT OUT",PlrSite,PLR_OK);''')
put(U/core/event,s)
ser=pkg+'Library/BaseSerialPortLibNull/BaseSerialPortLibNull.c'
s=(O/ser).read_text().replace('#include <Base.h>','#include <Base.h>\n#include <PlrTrace.h>')
i=s.index('  return 0;',s.index('SerialPortWrite ('))
s=s[:i]+'''  if (!Buffer || !NumberOfBytes || !PlrTraceValid() || PLR_TRACE->stop) return 0;
  UINT64 offset=PLR_TRACE->serial;
  for(UINTN i=0;i<NumberOfBytes;i++)
    PLR_TRACE->text[(offset+i)&(PLR_SERIAL_SIZE-1)]=Buffer[i];
  PLR_TRACE->serial=offset+NumberOfBytes;
  return NumberOfBytes;'''+s[i+11:]
put(U/ser,s)
dis='Mu_Basecore/MdeModulePkg/Core/Dxe/Dispatcher/Dispatcher.c'
s=replace((O/dis).read_text(),'#include "DxeMain.h"','#include "DxeMain.h"\n#define PLR_PAINT\n#include <PlrTrace.h>')
s=replace(s,'        Status = CoreLoadImage (','        PlrTrace(DriverEntry->FileName.Data1,3,0,0,0,0);\n        Status = CoreLoadImage (')
stmt='        Status = CoreStartImage (DriverEntry->ImageHandle, NULL, NULL);'
s=replace(s,stmt,'''        EFI_LOADED_IMAGE_PROTOCOL *PlrImage=NULL;
        if (CoreHandleProtocol(DriverEntry->ImageHandle,&gEfiLoadedImageProtocolGuid,
            (VOID **)&PlrImage)!=EFI_SUCCESS) PlrImage=NULL;
        PlrTrace(DriverEntry->FileName.Data1,1,0,PlrImage?(UINTN)PlrImage->ImageBase:0,
                 PlrImage?PlrImage->ImageSize:0,0);
'''+stmt+'\n        PlrTrace(DriverEntry->FileName.Data1,2,Status,0,0,0);')
# Mailbox installs its protocol on another handle before mbox_drv_init.
# A failed entry is unloaded by CoreStartImage. Its table must never be
# treated as live by the subsequent APRIORI SCMI consumer (round 0ced).
s=replace(s,stmt,"""        STATIC BOOLEAN PlrMboxReady = FALSE;
        STATIC BOOLEAN PlrBridgeReady = FALSE;
        if (DriverEntry->FileName.Data1==0x4b4973ee && !PlrBridgeReady) {
          Status=EFI_NOT_READY;
          CoreUnloadImage (DriverEntry->ImageHandle);
        } else if (DriverEntry->FileName.Data1==0x9585984c && !PlrMboxReady) {
          Status=EFI_NOT_READY;
          PlrTrace(0,0x3a,Status,0,0,0);
          CoreUnloadImage (DriverEntry->ImageHandle);
        } else {
          Status = CoreStartImage (DriverEntry->ImageHandle, NULL, NULL);
          if (DriverEntry->FileName.Data1==0x41ebb6a6 && Status==EFI_SUCCESS) {
            EFI_GUID Shm={0x9c1eb71f,0xdd6c,0x4ed5,{0x9f,0x6a,0x5c,0xc0,0xca,0x78,0x9f,0x16}};
            VOID *Bridge=NULL;
            PlrBridgeReady=CoreLocateProtocol(&Shm,NULL,&Bridge)==EFI_SUCCESS && Bridge!=NULL;
          }
          if (DriverEntry->FileName.Data1==0xe3095547)
            PlrMboxReady = (Status == EFI_SUCCESS);
        }""")
put(U/dis,s)
locate='Mu_Basecore/MdeModulePkg/Core/Dxe/Hand/Locate.c'
s=replace((O/locate).read_text(),'#include "DxeMain.h"','#include "DxeMain.h"\n#include <PlrTrace.h>')
s=replace(s,'Done:\n  CoreReleaseProtocolLock ();\n  return Status;\n}\n\n/**\n  Function returns an array of handles', '''Done:
  CoreReleaseProtocolLock ();
  if(Protocol->Data1==0x77ed108d && PlrTraceValid() && PLR_TRACE->mailboxBase &&
     (UINTN)__builtin_return_address(0)==PLR_TRACE->mailboxBase+0x4438) {
    PlrTrace(0,0x3d,Status==EFI_SUCCESS && !*Interface?EFI_PROTOCOL_ERROR:Status,0x4438,0,0);
  }
  return Status;
}

/**
  Function returns an array of handles''')
put(U/locate,s)
stall='Mu_Basecore/MdeModulePkg/Core/Dxe/Misc/Stall.c'
put(U/inc/'PlrStall.h',(D/'PlrStall.h').read_text())
s=replace((O/stall).read_text(),'#include "DxeMain.h"','#include "DxeMain.h"\n#define PLR_PAINT\n#include <PlrTrace.h>\n#include <PlrStall.h>')
s=replace(s,'  if (gMetronome == NULL) {','''  PlrStall(Microseconds,(UINTN)__builtin_return_address(0),(UINTN)__builtin_frame_address(0));
  if (gMetronome == NULL) {''')
put(U/stall,s)
gcd='Mu_Basecore/MdeModulePkg/Core/Dxe/Gcd/Gcd.c'
s=replace((O/gcd).read_text(),'#include "DxeMain.h"','#include "DxeMain.h"\n#define PLR_PAINT\n#include <PlrTrace.h>')
s=replace(s,'  return CoreConvertSpace (GCD_SET_ATTRIBUTES_MEMORY_OPERATION, (EFI_GCD_MEMORY_TYPE)0, (EFI_GCD_IO_TYPE)0, BaseAddress, Length, 0, Attributes);','''  EFI_STATUS Result=CoreConvertSpace (GCD_SET_ATTRIBUTES_MEMORY_OPERATION, (EFI_GCD_MEMORY_TYPE)0, (EFI_GCD_IO_TYPE)0, BaseAddress, Length, 0, Attributes);
  volatile PLR_TRACE_DATA *q=PLR_TRACE;
  if(Attributes==EFI_MEMORY_WC && PlrTraceValid() && !q->stop &&
      q->dwcBase && (UINTN)__builtin_return_address(0)==q->dwcBase+0xe664) {
    // Include the eight-byte SETUP allocation at +1818 and the two
    // transfer buffers, which all predate the first HandleEvent call.
    if(!EFI_ERROR(Result))PlrUsbRecord(PLR_U_WC,((Length>>12)<<48)|BaseAddress);
    else PlrUsbRecord(PLR_U_FAIL,Result);
    if(!EFI_ERROR(Result) && q->firstPoll){
      if(q->dmaCount<3 && Length==4096)q->dmaPage[q->dmaCount]=BaseAddress;
      ++q->dmaCount;
    }
    else if(EFI_ERROR(Result))q->wcError=Result;
  }
  return Result;''')
put(U/gcd,s)
pool='Mu_Basecore/MdeModulePkg/Core/Dxe/Mem/Pool.c'
s=replace((O/pool).read_text(),'#include "DxeMain.h"','#include "DxeMain.h"\n#define PLR_PAINT\n#include <PlrTrace.h>')
alloc_end='      *Buffer,\n      NULL\n      );\n    InstallMemoryAttributesTableOnMemoryAllocation (PoolType);'
s=replace(s,alloc_end,alloc_end+'''
    volatile PLR_TRACE_DATA *q=PLR_TRACE;
    // UsbfnDwc3Dxe +8d00 allocates the ring context after the TRB page.
    if(Size==0x38 && PoolType==EfiBootServicesData && PlrTraceValid() &&
       q->firstPoll && !q->stop && q->dwcBase && q->dmaCount>=2 &&
       (UINTN)__builtin_return_address(0)==q->dwcBase+0xcf74 && q->epRings<2) {
      ++q->epRings;
    }''')
put(U/pool,s)
timer='Mu_Basecore/ArmPkg/Drivers/TimerDxe/TimerDxe.c'
s=replace((O/timer).read_text(),'#include "TimerDxe.h"','#include "TimerDxe.h"\n#define PLR_PAINT\n#include <PlrTrace.h>')
# Update the timer first. Never draw a line in the normal IRQ path.
s=replace(s,'  gBS->RestoreTPL (OriginalTPL);\n}', '''  STATIC UINT64 NextSample;
  volatile PLR_TRACE_DATA *q=PLR_TRACE;
  if(PlrTraceValid() && !q->stop){
    ++q->ticks;
    if(q->opening){
      if(q->ticks==q->irqAtStart+1)PlrMark(PLR_IRQ,PLR_OK);
      UINT64 now;
      __asm__ volatile("mrs %0,cntpct_el0":"=r"(now));
      if(q->callBegan && now>=NextSample && now-q->callBegan>=4800000ULL) {
        EFI_SYSTEM_CONTEXT_AARCH64 *ctx=SystemContext.SystemContextAArch64;
        NextSample=now+19200000ULL;
        PlrSlowPoll(now,ctx->ELR,ctx->LR);
      }
    }
  }
  gBS->RestoreTPL (OriginalTPL);
}''')
put(U/timer,s)
watch='Mu_Basecore/MdeModulePkg/Universal/WatchdogTimerDxe/WatchdogTimer.c'
s=replace((O/watch).read_text(),'#include "WatchdogTimer.h"','#include "WatchdogTimer.h"\n#define PLR_PAINT\n#include <PlrTrace.h>')
s=replace(s,'  REPORT_STATUS_CODE (EFI_ERROR_CODE | EFI_ERROR_MINOR,', '''  if(PlrTraceValid() && PLR_TRACE->usbPhase && !PLR_TRACE->stop){
    PlrMark(PLR_END,0xffba83ff);
    PlrPaint(0,"EFI WD  ",mWatchdogTimerPeriod/10000ULL,0xffba83ff);
  }
  REPORT_STATUS_CODE (EFI_ERROR_CODE | EFI_ERROR_MINOR,''')
put(U/watch,s)
def apply_trace(exception_source,bds_source):
    exc='Mu_Basecore/UefiCpuPkg/Library/CpuExceptionHandlerLib/AArch64/CpuExceptionHandlerLib.c'
    s=exception_source
    s=replace(s,'#include <Uefi.h>','#include <Uefi.h>\n#define PLR_PAINT\n#include <PlrTrace.h>')
    s=replace(s,'  __asm__ volatile ("msr daifset,#15;', '''  EFI_SYSTEM_CONTEXT_AARCH64 *ctx=SystemContext.SystemContextAArch64;
  if(PlrTraceValid() && PLR_TRACE->usbPhase && !PLR_TRACE->stop)PlrMark(PLR_END,PLR_FAULT);
  PlrTrace(0,0xee,ExceptionType,ctx->ELR,ctx->ESR,ctx->FAR);
  if(PlrTraceValid()) {
    PlrPaint(5,"LR      ",ctx->LR,0xffffba61);
    PlrPaint(6,"SP      ",ctx->SP,0xff52dbff);
  }
  UINT64 start,ticks;
  __asm__ volatile("mrs %0,cntpct_el0":"=r"(start));
  do {__asm__ volatile("mrs %0,cntpct_el0":"=r"(ticks));} while (ticks-start<19200000ULL*10);
  __asm__ volatile ("msr daifset,#15;''')
    put(U/exc,s)
    bds=P+'PlrBds.c'
    s=bds_source
    s=replace(s,'#include "PlrPanel.h"','#include "PlrPanel.h"\n#define PLR_PAINT\n#include <PlrTrace.h>')
    s=replace(s,'  EFI_STATUS UsbStatus=StartUsbDevices();','''  PlrTrace(0,0x10,0,0,0,0);
  EFI_STATUS UsbStatus=StartUsbDevices();
  PlrTrace(0,0x11,UsbStatus,0,0,0);''')
    put(U/P/'PlrStream.h',(D/'PlrStream.h').read_text())
    s=replace(s,'STATIC PlrSession mLink;', '#include "PlrStream.h"\nSTATIC PlrSession mLink;')
    s=replace(s,'mLink.send=PlrCableSend;', 'mLink.send=SendWithDebug;')
    s=replace(s,'mLink.receive=PlrCableReceive;', 'mLink.receive=ReceiveWithDebug;')
    s=replace(s,'  Status=gBS->InstallProtocolInterface(&mSelf,','''  PlrTrace(0,0x12,0,0,0,0);
  StreamReady=TRUE;
  if(!FlushDebug(mLink.owner))goto Cold;
  Status=gBS->InstallProtocolInterface(&mSelf,''')
    s=replace(s,'  mReport.Status=Status;', '''  if(mReport.Stage==1 && !mLink.owner) {
    // The USB open failed and the adapter has returned. Keep the original
    // USB error and last stage visible. Do not renew the recovery watchdog.
    (VOID)gBS->Stall(4000000);
  } else {
    PlrTrace(0,0xe1,Status,0,0,0);
  }
  mReport.Status=Status;''')
    put(U/bds,s)
    cable=P+'PlrCable.c'
    s=(F/'PlrCable.c').read_text().replace('#include "PlrCable.h"','#include "PlrCable.h"\n#define PLR_PAINT\n#include <PlrTrace.h>\n#include <PlrUsbSid.h>')
    s=replace(s,'  if(bs->LocateProtocol(&id,NULL,(VOID **)&c->usb)!=EFI_SUCCESS || !c->usb) return NULL;', '''  EFI_STATUS ret=bs->LocateProtocol(&id,NULL,(VOID **)&c->usb);
  PlrTrace(0,0x21,ret,0,0,0);
  if(ret!=EFI_SUCCESS || !c->usb)return NULL;''')
    # The standard Start method builds the USB2-only endpoint table. The
    # extended entry otherwise keeps SuperSpeed descriptors in the core.
    s=replace(s,'  if(p->start(dev,cfg,qual,bos,4,strings)!=EFI_SUCCESS) return NULL;', '''  ret=p->start(dev,cfg,qual,bos,4,strings);
  PlrTrace(0,0x22,ret,0,0,0);
  if(ret!=EFI_SUCCESS)return NULL;''')
    s=replace(s,'  if(!waitFor(c,ENUM_MS,0)) goto failed;', '''  if(bs->SetWatchdogTimer(16,0x10001,0,NULL)!=EFI_SUCCESS)goto failed;
  PlrTrace(0,0x23,0,0,0,0);
  UINT64 flags,ctrl;
  __asm__ volatile("mrs %0,daif; mrs %1,cntv_ctl_el0":"=r"(flags),"=r"(ctrl));
  PlrPaint(0,"SCM MBOX",PLR_TRACE->mailboxStatus,PLR_TRACE->mailboxStatus?0xffffa371:0xff82ee94);
  PlrLegend();
  UINT64 then=cableTicks();
  PlrPaint(9,"PRE /USB",(((PLR_SAVE[120]-PLR_SAVE[119])/19200ULL)<<32)|
           (UINT32)((then-PLR_SAVE[119])/19200ULL),0xffb7cadb);
  PlrPaint(2,"IRQ CNT ",PLR_TRACE->ticks,0xffb7cadb);
  // C.11 UsbConfigDxe 411c, 41e8, 4240 create/configure/attach USB0.
  // 427c stores 1 even if Attach failed. Only the byte at 4280 (+157a4)
  // reflects the attach return. Do not follow any HAL object pointers.
  UINT64 iom=0xffff;
  if(PLR_TRACE->configBase) {
    volatile CONST UINT8 *cfg=(volatile CONST UINT8 *)(UINTN)PLR_TRACE->configBase;
    iom=((UINT64)cfg[0x157a0]<<8)|cfg[0x157a4];
    PlrTrace(0,0x3e,0,iom,0,0);
  }
  PlrPaint(3,"USB IOMM",(iom<<48)|(PLR_TRACE->hsSteps<<32)|(flags<<8)|(UINT8)ctrl,
           iom==0x101?0xff82ee94:0xffffb54a);
  UINT64 prior=PLR_TRACE->usbPrior,attached=PlrUsbRoutes(PLR_SID_REGS,NULL);
  UINT64 active=attached;
  if(iom==0x101 && PlrTraceValid())
    active=PlrUsbReconcile(PLR_SID_REGS,prior,attached,PLR_TRACE->usbOccupied);
  PlrTrace(0,0x45,0,prior,0,0);
  PlrTrace(0,0x46,0,attached,0,0);
  PlrTrace(0,0x47,0,active,0,0);
  PlrPaint(4,"SID OLD ",prior,0xffb7cadb);
  PlrPaint(5,"SID HAL ",attached,0xffb7cadb);
  PlrPaint(6,"SID NOW ",active,((active>>40)&65535)==0x100?PLR_OK:PLR_WARN);
  if((UINT8)(active>>48)>1)goto failed; // release both buffers before returning
  if(!waitFor(c,ENUM_MS,0)) goto failed;
  PlrUsbRecord(PLR_U_COUNTS,PLR_TRACE->polled);
  PlrUsbRecord(PLR_U_PACKET,PLR_TRACE->setupBuffer);
  PLR_TRACE->opening=0;
  if(bs->SetWatchdogTimer(60,0x10001,0,NULL)!=EFI_SUCCESS)goto failed;
  PlrMark(PLR_END,PLR_OK);
  PlrTrace(0,0x24,0,0,0,0);
  volatile PLR_TRACE_DATA *q=PLR_TRACE;
  PlrTrace(0,0x3f,q->runError,q->runPair,0,0);
  if(q->setupTrb)PlrTrace(0,0x40,q->setupTrb,q->setupBuffer,0,0);
  PlrTrace(0,0x41,q->firstTicks,q->polled,0,0);
  PlrTrace(0,0x42,q->evtAck,(q->evtBytes<<32)|(UINT32)q->dcfg,0,0);
  PlrTrace(0,0x43,q->firstNotice,q->lastNotice,0,0);
  PlrTrace(0,0x44,0,q->commandResult,0,0);''')
    put(U/cable,s)
