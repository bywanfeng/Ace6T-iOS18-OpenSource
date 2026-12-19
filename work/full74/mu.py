"""Combine the existing direct SEC, board drivers and complete UniXNU firmware."""
from pathlib import Path
from cable import D,W,F,put,replace,cut,src
import os,json
os.umask(0o077)
U=D/'uefi/mu'
O=W/'mu-order/uefi/mu'
H=W/'mu-high74/uefi/mu'
Q='Silicon/Silicium/SiliciumPkg/Sec/'
P='Platforms/OnePlus/macanPkg/'
for file in ['Lease.h','Observe.h','PlrDirect.c','PlrLive.h','PlrReturn.S','Sec.c','Sec.inf','SecAudit.c']:
    value=(H/Q/file).read_text()
    if file=='Lease.h':
        value=value.replace('0xa8800000ULL','0xa8700000ULL')
    if file=='PlrReturn.S':
        value=replace(value,'  add x6,x5,#4096','  add x6,x5,#0x40000')
        value=replace(value,'  add x5,x5,#0xd000\n  add x6,x5,#0x40000','  add x6,x5,#0x4d000')
    put(U/Q/file,value)
# The outer Android DTB remains unchanged. Publish a private copy pointing at
# the embedded, read-only FAT. Do not treat the Android vendor initrd as a file.
s=(H/Q/'PlrRam.c').read_text()
old=(O/Q/'PlrRam.c').read_text()
cell=old[old.index('STATIC\nBOOLEAN\nPlrReplaceCell'):old.index('EFI_STATUS\nPlrPublishRam')]
s=replace(s,'EFI_STATUS\nPlrPublishRam',cell+'EFI_STATUS\nPlrPublishRam')
s=replace(s,'  return BuildGuidDataHob (&mPlrEntryGuid,&Dtb,sizeof (Dtb)) ? EFI_SUCCESS : EFI_OUT_OF_RESOURCES;', '''  CONST UINT64 Fat=0xa8800000ULL;
  CONST UINT8 *Boot=PLR_RAM_POINTER(Fat);
  if (Size>SIZE_2MB || Fat+PLR_FAT_SIZE!=0xb0800000ULL ||
      CompareMem(Boot+82,"FAT32   ",8) || CompareMem(Boot+71,"UNIXNU     ",11) ||
      ReadUnaligned32((CONST UINT32 *)(Boot+32))!=PLR_FAT_SIZE/512) return EFI_COMPROMISED_DATA;
  VOID *Private=(VOID *)(UINTN)0xa8200000ULL;
  CopyMem(Private,Fdt,Size);
  UINT64 Readback;
  if (!PlrReplaceCell(Private,Chosen,"linux,initrd-start",Fat) ||
      !PlrReplaceCell(Private,Chosen,"linux,initrd-end",Fat+PLR_FAT_SIZE) ||
      FdtCheckHeader(Private)!=0 ||
      !PlrAddress(Private,Chosen,"linux,initrd-start",&Readback) || Readback!=Fat ||
      !PlrAddress(Private,Chosen,"linux,initrd-end",&Readback) || Readback!=Fat+PLR_FAT_SIZE)
      return EFI_COMPROMISED_DATA;
  Dtb=(UINT64)(UINTN)Private;
  return BuildGuidDataHob (&mPlrEntryGuid,&Dtb,sizeof (Dtb)) ? EFI_SUCCESS : EFI_OUT_OF_RESOURCES;''')
put(U/Q/'PlrRam.c',s)
for file in ['Mu_Basecore/MdePkg/Library/BaseFdtLib/PlrLive.h']:
    put(U/file,(H/file).read_text())
dsc='Silicon/Silicium/SiliciumPkg/SiliciumPkg.dsc.inc'
s=replace((O/dsc).read_text(),'PcdDebugPropertyMask|0x2F','PcdDebugPropertyMask|0x27')
import board_dt
kernel_service='macanPkg/PlrKernelDxe.inf'
for file in ['PlrKernelDxe.c','PlrKernelDxe.inf']:
    put(U/P/file,(D/file).read_text())
s=replace(s,'  macanPkg/PlrBds.inf','  '+kernel_service+'\n  '+board_dt.mod+'\n  macanPkg/PlrBds.inf')
fb='SiliciumPkg/Drivers/SimpleFbDxe/SimpleFbDxe.inf'
put(U/dsc,replace(s,'  macanPkg/PlrBds.inf','  macanPkg/PlrBds.inf\n  '+fb))
# Keep firmware heaps, DMA and code in low conventional memory. Only
# AllocateAddress requests from the DarwinBoot allocator need upper RAM.
pg='Mu_Basecore/MdeModulePkg/Core/Dxe/Mem/Page.c'
s=(O/pg).read_text()
s=replace(s,'  // Attempt to find free pages in the preferred bin based on the requested memory type','''  // PLR110 dedicated high bank is used only via AllocateAddress.
  if (MaxAddress>MAX_UINT32) MaxAddress=MAX_UINT32;
  // Attempt to find free pages in the preferred bin based on the requested memory type''')
put(U/pg,s)
pri=P+'Include/APRIORI.inc'
s=(O/pri).read_text()
def schedule(x):
    dep='  INF MdeModulePkg/Universal/PCD/Dxe/Pcd.inf'
    x=replace(x,dep,dep+'\n  INF '+kernel_service)
    timer='  INF ArmPkg/Drivers/TimerDxe/TimerDxe.inf'
    return replace(x,timer,timer+'\n  INF '+board_dt.mod)
s=schedule(s)
# Follow the same board's default simple framebuffer branch. DisplayDxe's
# dependencies are absent here. Never force it before USB or expose two GOPs.
import re
def omit(x,driver):
    pat=r'(?ms)^  FILE DRIVER = [A-F0-9-]+ \{\n(?:(?!^  \}).)*?SECTION UI = "'+driver+r'"\n  \}\n'
    val,n=re.subn(pat,'',x)
    assert n==1,driver
    return val
drivers=P+'Include/PlrDrivers.inc'
normal=(O/drivers).read_text()
# 92cad1d1d8ff6f48: OplusProject+0x1d58 accesses an absent physical
# filesystem. Omit in BOTH lists. Never expose UFS to retrieve ocdt. Only
# DisplayDxe (unused) and an earlier PMIC client contain its protocol GUID.
# RscDxe +0x15c0 requests "sde" from a static cam/pcie-only table.
# Its entry returns EFI_NO_MAPPING. No other selected driver or dependency
# uses its 3806cdf0 protocol, and this target runs SimpleFb for scanout.
for driver in ['DisplayDxe','CPRDxe','OplusProject','RscDxe']:
    s=omit(s,driver)
    normal=omit(normal,driver)
# fd702f9a87363f71: FvUtilsDxe+0x8520 needs XBL's FV list. No other PE
# or DEPEX consumes its bc9b4091 protocol. As in stock macan's board config,
# keep the DXE Core FV2 provider and the single embedded FAT payload.
normal=omit(normal,'FvUtilsDxe')
import c11
s,normal=c11.install(s,normal)
put(U/drivers,normal)
dx=P+'Include/DXE.inc'
put(U/dx,schedule((O/dx).read_text())+'\n  INF '+fb+'\n')
# UsbfnDwc3Dxe's real DEPEX needs BDS, DriverBinding and the architectural
# protocols. Install PlrBds early. Only DxeMain can call it after dispatch.
idx=s.rindex('  FILE DRIVER =',0,s.index('UsbPwrCtrlDxe'))
s=s[:idx]+"""  INF macanPkg/PlrBds.inf
  INF MdeModulePkg/Universal/Disk/DiskIoDxe/DiskIoDxe.inf
  INF MdeModulePkg/Universal/Acpi/AcpiTableDxe/AcpiTableDxe.inf
  INF """+fb+'\n'+s[idx:]
put(U/pri,s)
for name in ['PlrSession.h','PlrCable.h']:
    put(U/P/name,(F/name).read_text())
b=(O/P/'PlrBds.c').read_text().replace('#include "PlrDisplayReport.h"','#include "PlrSession.h"')
# 3617fbcbc1e28b73: FAT was installed before the USB handshake. Mu
# DriverSupport.c returns NOT_FOUND when ConnectController starts no new
# driver. Use the existing FS on the same validated, read-only RAM handle.
b=replace(b,'''  Status = gBS->ConnectController(Ram,NULL,NULL,TRUE);
  if (EFI_ERROR(Status) && Status!=EFI_ALREADY_STARTED) return Status;
  Status = gBS->HandleProtocol(Ram,&gEfiSimpleFileSystemProtocolGuid,(VOID **)&Fs);
  if (EFI_ERROR(Status) || !Fs || !Fs->OpenVolume) return EFI_NOT_FOUND;''','''  Status = gBS->HandleProtocol(Ram,&gEfiSimpleFileSystemProtocolGuid,(VOID **)&Fs);
  PlrTrace(0,0x48,Status,(UINTN)Ram,0,0);
  if (Status==EFI_UNSUPPORTED || Status==EFI_NOT_FOUND) {
    Status = gBS->ConnectController(Ram,NULL,NULL,TRUE);
    if (EFI_ERROR(Status) && Status!=EFI_ALREADY_STARTED && Status!=EFI_NOT_FOUND) return Status;
    Status = gBS->HandleProtocol(Ram,&gEfiSimpleFileSystemProtocolGuid,(VOID **)&Fs);
  }
  if (EFI_ERROR(Status)) return Status;
  if (!Fs || !Fs->OpenVolume) return EFI_PROTOCOL_ERROR;''')
b=cut(b,'// An unsuccessful return','STATIC EFI_BDS_ARCH_PROTOCOL mBds', '''STATIC PlrSession mLink;
STATIC EFI_GUID mSessionGuid=PLR_SESSION_GUID;
STATIC VOID EFIAPI SelectBoot(IN EFI_BDS_ARCH_PROTOCOL *This)
{
  const volatile UINT64 *Save=(const volatile UINT64 *)(UINTN)0xa8100000;
  EFI_STATUS Status=gBS->SetWatchdogTimer(60,0x10001,0,NULL);
  if (EFI_ERROR(Status) || !Save[59] || Save[116]!=0xfc800000ULL ||
     Save[117]!=0x02b00000ULL || (Save[118]&3)!=3) goto Cold;
  EFI_STATUS UsbStatus=StartUsbDevices();
  mReport.Stage=1;
  mLink.nonce=Save[59];
  mLink.send=PlrCableSend;
  mLink.receive=PlrCableReceive;
  mLink.close=PlrCableClose;
  mLink.owner=PlrCableOpen(gBS);
  Status=EFI_NOT_READY;
  if(!mLink.owner || !PlrCableBuffers(mLink.owner,&mLink.rx,&mLink.tx))goto Cold;
  if(!PlrLog(&mLink,1,UsbStatus,Save[24],Save[25],Save[26],Save[118]))goto Cold;
  Status=gBS->InstallProtocolInterface(&mSelf,&mSessionGuid,EFI_NATIVE_INTERFACE,&mLink);
  if(EFI_ERROR(Status))goto Cold;
  EFI_STATUS Display=PlrObservePanel(gBS);
  if(!PlrLog(&mLink,0x11,Display,PlrPanelLog.GopCount,PlrPanelLog.ReservedStart,
             PlrPanelLog.ReservedBytes,PlrPanelLog.ReservedType))goto Cold;
  Status=ConnectPayload();
  if(!PlrLog(&mLink,2,Status,0,0,0,0))goto Cold;
  if(Status==EFI_SUCCESS){mReport.Stage=2;Status=StartUniXnu();}
Cold:
  mReport.Status=Status;
  if(mLink.owner){
    (VOID)PlrLog(&mLink,0xe1,Status,mReport.Stage,0,0,0);
    (VOID)PlrStopSession(&mLink);
  }
  mReport.Stage=5;
  if (gRT && gRT->ResetSystem) gRT->ResetSystem(EfiResetCold,Status,0,NULL);
  __asm__ volatile ("msr daifset,#15; dsb sy; mov w0,#9; movk w0,#0x8400,lsl #16; mov x1,xzr; mov x2,xzr; mov x3,xzr; smc #0" :::"x0","x1","x2","x3","memory");
  CpuDeadLoop();
}
''')
b=replace(b,'  mSelf=ImageHandle;','  // Arm before the first USB driver rather than after the entire dispatcher.\n  mSelf=ImageHandle;\n  (VOID)gBS->SetWatchdogTimer(60,0x10001,0,NULL);')
# The production PLR110 device tree limits this port to USB2 High Speed.
# Set only boot-service volatile values in our own emulated variable store.
# UsbConfigDxe +0x3f68, UsbfnDwc3Dxe +0x18dc/+0x3c44 read one byte each.
b=replace(b,'STATIC EFI_BDS_ARCH_PROTOCOL mBds', '''STATIC EFI_STATUS Usb2Policy(VOID)
{
  STATIC EFI_GUID Vendor={0x882f8c2b,0x9646,0x435f,{0x8d,0xe5,0xf2,0x08,0xff,0x80,0xc1,0xbd}};
  STATIC CHAR16 *Names[]={L"EnableHighSpeedOnlyForPri",L"HighSpeedOnlyForPrimary",L"UsbfnMaxSpeed"};
  // DWC3 DCFG.DEVSPD is 0 for high speed, 4 for SuperSpeed.
  UINT8 Want[]={1,1,0};
  for(UINTN i=0;i<ARRAY_SIZE(Names);i++){
    UINT8 value=0xff;
    UINT32 attrs=0;
    UINTN len=1;
    EFI_STATUS s=gRT->GetVariable(Names[i],&Vendor,&attrs,&len,&value);
    if(s==EFI_NOT_FOUND){
      s=gRT->SetVariable(Names[i],&Vendor,EFI_VARIABLE_BOOTSERVICE_ACCESS,1,&Want[i]);
      if(EFI_ERROR(s))return s;
      len=1;
      s=gRT->GetVariable(Names[i],&Vendor,&attrs,&len,&value);
    }
    if(EFI_ERROR(s))return s;
    if(len!=1 || value!=Want[i] || attrs!=EFI_VARIABLE_BOOTSERVICE_ACCESS)return EFI_UNSUPPORTED;
  }
  return EFI_SUCCESS;
}
STATIC EFI_BDS_ARCH_PROTOCOL mBds''')
b=replace(b,'  mSelf=ImageHandle;', '''  mSelf=ImageHandle;
  EFI_STATUS Policy=Usb2Policy();
  PlrTrace(0,0x3b,Policy,0,0,0);''')
bds_source=b
put(U/P/'PlrBds.inf',(O/P/'PlrBds.inf').read_text().replace('PlrDisplayReport.h','PlrSession.h'))

import hashlib
directory=Path('Driver/UniXNURamDiskDxe')
name=directory/'UniXNURamDiskDxe.c'
image=(D/'plr110-fat.img').read_bytes()
inventory=json.loads((D/'payload.json').read_text())
kernel=(D.parents[1]/json.loads((D.parents[1]/'port-full74/collection.json').read_text())['file']).read_bytes()
digest=hashlib.sha256(kernel).digest()
pos=image.find(kernel)
if (len(image)!=0x8000000 or not kernel or pos<=0 or pos%512 or
    image.find(kernel,pos+1)>=0 or digest.hex()!=inventory['files']['EFI/UniXNU/Payloads/kernel.macho'] or
    hashlib.sha256(image).hexdigest()!=inventory['sha256']):raise ValueError('contiguous FAT kernel unavailable')
header='''#include <Uefi.h>
#include "PlrBorrow.h"
STATIC EFI_GUID mBorrowGuid = PLR_BORROW_GUID;
STATIC PLR_BORROW mBorrow = { 1, 0, 0x8000000, %d, %d, {%s} };
'''%(pos,len(kernel),','.join('0x%02x'%v for v in digest))
ram=U/'UniXNUPkg'/name
tpl=(O/'UniXNUPkg'/name).read_text()
put(ram,cut(tpl,'#include <Uefi.h>', '};\n',header[:-3]))
meta=dict(offset=pos,length=len(kernel),kernel_sha256=digest.hex(),volume_sha256=inventory['sha256'])
put(D/'kernel-extent.json',json.dumps(meta,indent=2)+'\n')
print('FAT kernel extent',hex(pos),len(kernel))

# PLR110 live DTB: eight 256 KiB frames, with a 2 MiB limit. Some GICRs
# lack VLPIS; generic 128 KiB scanning then probes a hole, and the previous
# code used address zero if the CPU affinity couldn't be found.
gic='Mu_Basecore/ArmPkg/Drivers/ArmGicDxe/GicV3/ArmGicV3Dxe.c'
g=(O/gic).read_text()
g=cut(g,'    // Move to the next GIC Redistributor frame.', '  } while ((TypeRegister & ARM_GICR_TYPER_LAST)', '''    GicCpuRedistributorBase+=0x40000;
    if (GicCpuRedistributorBase-GicRedistributorBase>=0x200000) break;
''')
g=replace(g,'  RegValue = ArmGicV3GetControlSystemRegisterEnable ();','''  if (!mGicRedistributorBase) return EFI_NOT_FOUND;
  RegValue = ArmGicV3GetControlSystemRegisterEnable ();''')
put(U/gic,g)
# A genuine unhandled DXE exception otherwise dumps to an unattached console
# and executes CpuDeadLoop. Use the same PSCI reset as the SEC/board.
exc='Mu_Basecore/UefiCpuPkg/Library/CpuExceptionHandlerLib/AArch64/CpuExceptionHandlerLib.c'
s=(O/exc).read_text()
s=replace(s,'  DumpCpuContext (ExceptionType, SystemContext);','''  __asm__ volatile ("msr daifset,#15; dsb sy; mov w0,#9; movk w0,#0x8400,lsl #16; mov x1,xzr; mov x2,xzr; mov x3,xzr; smc #0" :::"x0","x1","x2","x3","memory");
  DumpCpuContext (ExceptionType, SystemContext);''')
exception_source=s
simple='Silicon/Silicium/SiliciumPkg/Drivers/SimpleFbDxe/SimpleFb.c'
s=replace((O/simple).read_text(),'  EFI_MEMORY_REGION_DESCRIPTOR FrameBufferRegion;','  EFI_MEMORY_REGION_DESCRIPTOR FrameBufferRegion = {0};')
s=replace(s,'  if (!FrameBufferRegion.Address) {','''  CONST volatile UINT64 *Save=(CONST volatile UINT64 *)(UINTN)0xa8100000;
  if (FrameBufferRegion.Address!=0xfc800000ULL || FrameBufferRegion.Length!=0x2b00000 ||
      FrameBufferRegion.MemoryType!=EfiReservedMemoryType || Save[116]!=FrameBufferRegion.Address ||
      Save[117]!=FrameBufferRegion.Length || (Save[118]&3)!=3) {''')
put(U/simple,s)

from trace_plr import apply_trace
apply_trace(exception_source,bds_source)
import env74
