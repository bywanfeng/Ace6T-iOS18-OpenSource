"""Bring back the macan Info_Blk contract for EnvDxeEnhanced."""
from cable import D,W,F,put,replace,cut,src
U=D/'uefi/mu'
O=W/'mu-order/uefi/mu'
lib='Silicon/Qualcomm/QcomPkg/Library/PlatformPeiLib/'
mem='Platforms/OnePlus/macanPkg/Library/MemoryMapLib/MemoryMapLib.c'
s=(W/'mu-high74/uefi/mu'/mem).read_text()
# The 4 KiB hole below Info_Blk is the vectors region named by EnvDxe.
s=replace(s,'  {"Info_Blk",','  {"CPU_Vectors",        0xA7600000, 0x00001000, AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},\n  {"Info_Blk",')
put(U/mem,s)
s=(O/lib/'PlrPei.inf').read_text()
put(U/lib/'PlrPei.inf',s+'  gEfiInfoBlkHobGuid\n')
put(U/lib/'PlrSticky.h',(D/'PlrSticky.h').read_text())
s=(O/lib/'PlrPei.c').read_text()
s=replace(s,'  BuildFvHob (Base, Size);','''  EFI_MEMORY_REGION_DESCRIPTOR info={0};
  if (GetFirstGuidHob (&gEfiInfoBlkHobGuid) ||
      EFI_ERROR(LocateMemoryRegionByName("Info_Blk",&info)) ||
      info.Address!=0xa7601000ULL || info.Length!=4096 ||
      info.MemoryType!=EfiRuntimeServicesData)return EFI_COMPROMISED_DATA;
  BuildFvHob (Base, Size);
  // Same 8-byte address payload as BuildXblHobs in PlatformPei.c.
  if (!BuildGuidDataHob (&gEfiInfoBlkHobGuid, &info.Address, sizeof(info.Address)))
    return EFI_OUT_OF_RESOURCES;''')
s=replace(s,'  // No mutable registry or retained pointers into unloaded DXE images.\n  return EFI_UNSUPPORTED;', '''  // Same stateless install acknowledgement as macan ShimInstallLib.
  return (Name && Interface) ? EFI_SUCCESS : EFI_INVALID_PARAMETER;''')
s=replace(s,'STATIC EFI_SERIAL_PORT_LIBRARY mSerial = {','''#define PLR_PAINT
#include <PlrTrace.h>
#include "PlrSticky.h"
VOID EFIAPI PlrReturn (UINTN Stage, EFI_STATUS Status) __attribute__((noreturn));
/* Only the pinned EnvDxe library constructor runs here, before CPU/GIC,
 * timers, board devices and DMA. Never jump back after those have run. */
STATIC BOOLEAN EarlyCtorAssert(CONST UINT8 *p, UINTN n) {
  CONST volatile PLR_TRACE_DATA *q=PLR_TRACE;
  STATIC CONST CHAR8 prefix[]="ASSERT AutoGen.c +";
  if(n<sizeof(prefix) || CompareMem(p,prefix,sizeof(prefix)-1) ||
     q->driver!=0x90a49afd || !q->count || q->count>16) return FALSE;
  for (UINTN i=0;i<q->count;i++) {
    UINT64 driver=q->events[i].driver;
    if(driver!=0x80cf7257 && driver!=0x274cbce1 && driver!=0x90a49afd) return FALSE;
    if(driver==0x90a49afd && q->events[i].code==2) return FALSE;
  }
  UINT64 daif,el;
  __asm__ volatile("mrs %0,daif; mrs %1,CurrentEL":"=r"(daif),"=r"(el));
  return el==4 && (daif&0x3c0)==0x3c0;
}
// Last console lines from the current vendor driver on the confirmed panel.
STATIC UINTN PlrShimWrite(UINT8 *p, UINTN n) {
  UINTN done=SerialPortWrite(p,n);
  if (!done || !PlrTraceValid() || PLR_TRACE->busy || PLR_TRACE->stop || PLR_TRACE->opening) return done;
  PLR_TRACE->busy=1;
  PlrSticky();
  UINT64 end=PLR_TRACE->serial;
  for (UINTN y=0;y<6 && end;y++){
    while(end && PLR_TRACE->text[(end-1)&(PLR_SERIAL_SIZE-1)]<32)end--;
    if(!end)break;
    UINT64 first=end;
    while(first && end-first<58 && PLR_TRACE->text[(first-1)&(PLR_SERIAL_SIZE-1)]>=32)first--;
    CHAR8 line[58];
    for(UINTN x=0;x<58;x++)line[x]=x<end-first?PLR_TRACE->text[(first+x)&(PLR_SERIAL_SIZE-1)]:' ';
    PlrRender(1160+(5-y)*48,58,line,3,0xffefcf92);
    end=first;
  }
  PLR_TRACE->busy=0;
  if(EarlyCtorAssert(p,n)) {
    PLR_TRACE->stop=1;
    PlrReturn(0x650,EFI_ABORTED);
  }
  return done;
}
STATIC EFI_SERIAL_PORT_LIBRARY mSerial = {''')
s=replace(s,'0x10001, SerialPortRead, SerialPortWrite,','0x10001, SerialPortRead, PlrShimWrite,')
s=replace(s,'  if (Version > Supported) return EFI_INCOMPATIBLE_VERSION;', '''  if (Version > Supported) {
    PlrTrace(0,0x31,Version,0,0,0);
    return EFI_INCOMPATIBLE_VERSION;
  }''')
put(U/lib/'PlrPei.c',s)
