"""Full, protocol-driven D74 DarwinBoot. Uses the existing verified media overlay."""
from cable import D,W,F,put,replace,cut,src
import subprocess
s=subprocess.check_output(['patch','--batch','--fuzz=0','-s','-o','-','-i',
    str(W.parent/'port-full74/device/patches/plr-darwin-audio.patch'),
    str(W/'fw-d74/out/DarwinBoot-PLR.c')],text=True)
s=replace(s,'#include "PlrPool.h"','''#include "PlrPool.h"
#include "PlrSession.h"
_Static_assert(sizeof(PlrLifetime)+PLR_LIFE_AT<=PLR_RECEIPT_OFFSET,"boot page overlap");
_Static_assert(sizeof(DARWIN_BOOT_ARGS)==PLR_LIFE_AT,"boot page ABI");
static __attribute__((noreturn)) void PlrColdReset(void){
  __asm__ volatile ("msr daifset,#15; dsb sy; mov w0,#9; movk w0,#0x8400,lsl #16; mov x1,xzr; mov x2,xzr; mov x3,xzr; smc #0" :::"x0","x1","x2","x3","memory");
  for(;;)__asm__ volatile("wfi");
}
static int PlrAperture(const void *m,UINTN bytes,UINTN stride){
  if(!m || stride<sizeof(EFI_MEMORY_DESCRIPTOR) || bytes%stride)return 0;
  UINTN seen=0;
  for(UINTN i=0;i<bytes;i+=stride){
    const EFI_MEMORY_DESCRIPTOR *v=(const void *)((const UINT8 *)m+i);
    if(!v->NumberOfPages || v->NumberOfPages>(MAX_UINT64-v->PhysicalStart)/4096)return 0;
    UINT64 end=v->PhysicalStart+v->NumberOfPages*4096;
    if(v->PhysicalStart>=PLR_PANEL_AT+PLR_PANEL_LEN || end<=PLR_PANEL_AT)continue;
    if(v->Type!=EfiReservedMemoryType || (v->Attribute&EFI_MEMORY_RUNTIME))return 0;
    seen+=MIN(end,PLR_PANEL_AT+PLR_PANEL_LEN)-MAX(v->PhysicalStart,PLR_PANEL_AT);
  }
  return seen==PLR_PANEL_LEN;
}''')
s=replace(s,'  UINT64                          Epoch;', '''  UINT64                          Epoch;
  EFI_GUID                        SessionId=PLR_SESSION_GUID;
  PlrSession                     *Link=NULL;
  PlrSpan                         Exclusion={PLR_PANEL_AT,PLR_PANEL_LEN};
  if(gBS->LocateProtocol(&SessionId,NULL,(VOID **)&Link)!=EFI_SUCCESS || !Link ||
     !Link->nonce || !PlrLog(Link,3,0,DarwinCurrentEl(),0,0,0))return EFI_NOT_READY;''')
s=replace(s,'  Status = ReadBootVideo (Video);\n  if (EFI_ERROR (Status)) { goto Fail; }','''  Status = ReadBootVideo (Video);
  if (!EFI_ERROR(Status) && Video[0]>=PLR_PANEL_AT && Video[0]<PLR_PANEL_AT+PLR_PANEL_LEN &&
      ((Video[3]==1272 && Video[4]==2800) || (Video[3]==1080 && Video[4]==2378)) &&
      Video[2]<=65536 && Video[2]*Video[4]<=PLR_PANEL_AT+PLR_PANEL_LEN-Video[0]) {
    Exclusion=(PlrSpan){Video[0],Video[2]*Video[4]};
  } else {
    ZeroMem(Video,sizeof(Video));
  }
  if(!PlrLog(Link,4,Status,Video[0],Video[2],Video[3],Video[4])){Status=EFI_DEVICE_ERROR;goto Fail;}''')
s=replace(s,'      !((Video[3] == 1272 && Video[4] == 2800) || (Video[3] == 1080 && Video[4] == 2378)) ||\n','')
s=replace(s,'  Epoch = READ_SYSREG (cntvct_el0);','''  Epoch = Link->nonce;
  Reservation->life.tag=PLR_LIFE_TAG;
  Reservation->life.epoch=Epoch;
  if(!PlrLog(Link,0x41,0,Address,WindowSize,ArgsAddress,Kernel.Entry-Kernel.Base)){
    Status=EFI_DEVICE_ERROR;goto Fail;
  }''')
s=replace(s,'                       (PlrSpan){Video[0], Video[2] * Video[4]}, Epoch,','                       Exclusion, Epoch,')
s=replace(s,'    if (!PlrBootFinish (Reservation, Map, MapSize, Stride, Version) ||','''    if (!PlrAperture(Map,MapSize,Stride) ||
        !PlrBootFinish (Reservation, Map, MapSize, Stride, Version) ||''')
s=replace(s,'    Status = gBS->ExitBootServices (mImage, Key);\n    if (!EFI_ERROR (Status)) {','''    PlrLifetime *life=(PlrLifetime *)((UINT8 *)Args+PLR_LIFE_AT);
    Reservation->life.key=Key;
    Reservation->life.journalCrc=PlrFwRead((UINT8 *)Args+PLR_RECEIPT_OFFSET+PLR_RECEIPT_CRC,4);
    Reservation->life.treeCrc=PlrFwCrc(Reservation->record);
    if(!PlrLifeReady(&Reservation->life) || !Reservation->producerClosed || Reservation->producerActive)
      PlrColdReset();
    CopyMem(life,&Reservation->life,sizeof(*life));
    Status = gBS->ExitBootServices (mImage, Key);
    if (!EFI_ERROR (Status)) {
      life->entered=READ_SYSREG(cntpct_el0);
      life->leaseCrc=PlrLifeCrc(life);
      __asm__ volatile("dsb sy":::"memory");''')
s=s.replace('CpuDeadLoop ();','PlrColdReset ();')
s=replace(s,'Fail:\n  if (!PlrCloseMedia', '''Fail:
  (VOID)PlrLog(Link,0xe4,Status,Media.slot,Media.next,Media.usbBytes,
               Reservation?Reservation->life.offered:0);
  if (!PlrCloseMedia''')
# Disable raw error painting on an unvalidated GOP. BDS reports failure via USB.
s=cut(s,'// Large diagnostic text','STATIC\nEFI_STATUS\nAllocateWindow','''static void DiagDraw (const CHAR16 *text,UINTN line) {(void)text;(void)line;}

''')
# Reuse the native DarwinEnter green stamp on the exact D784 BGRA mode.
# Keep boot_args.Video intact for XNU and the eventual display owner.
s=replace(s,'  Epoch = Link->nonce;', '''  _Static_assert(__builtin_offsetof(DARWIN_BOOT_ARGS,Video)==0x28, "arm64 boot_args");
  UINT64 Stamp=(Video[0]==PLR_PANEL_AT && Video[1]==1 && Video[2]==5088 &&
      Video[3]==1272 && Video[4]==2800 && Video[5]==32) ? PLR_PANEL_AT : 0;
  Epoch = Link->nonce;''')
assert s.count(', Video[0], Video[2] * Video[4]);')==2
s=s.replace(', Video[0], Video[2] * Video[4]);',', Stamp, Stamp ? 5088ULL*2800 : 0);')
put(F/'DarwinBoot-PLR.c',s)
s=src('fw-link74/config.py').replace('work/fw-link74/out','work/full74/link/out')
put(D/'link/config.py',s)
s=src('fw-link74/build.sh').replace('cd "$(dirname "$0")/../.."','cd "$(dirname "$0")/../../.."').replace('d=work/fw-link74','d=work/full74/link').replace('fw=work/fw-d74/out','fw=work/full74/fw/obj')
s=s[:s.index('"$py" "$d/audit.py"')]
s=s.replace('  if [[ "$f" == *.S ]]; then','  if [[ "$obj" -nt "$f" && "$obj" -nt "$d/config.py" && "$obj" -nt "$d/build.sh" ]]; then :\n  elif [[ "$f" == *.S ]]; then')
s=s.replace('PlrMedia,PlrCable,Digest','PlrMedia,Digest')
# No preferred physical base. DXE chooses free pages for this relocatable PE.
s=replace(s,'/nodefaultlib /timestamp:0','/nodefaultlib /base:0 /timestamp:0')
s+='''work/uefi-dev/out/host/GenFw -e UEFI_DRIVER -o "$o/DarwinBoot.fw.efi" "$o/DarwinBoot.efi"
cp "$o/DarwinBoot.fw.efi" work/full74/uefi/mu/Binaries/macan/DarwinBoot.fw.efi
'''
s=replace(s,"| rg '^#define","| grep -E '^#define")
put(D/'link/build.sh',s)
