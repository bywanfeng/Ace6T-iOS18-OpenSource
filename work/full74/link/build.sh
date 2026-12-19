#!/bin/bash
set -euo pipefail
umask 077
cd "$(dirname "$0")/../../.."
d=work/full74/link
o=$d/out
fw=work/full74/fw/obj
md=work/uefi-dev/staging/uefi/mu/Mu_Basecore/MdePkg
lib=$md/Library
entry=work/board/pinned/DarwinBoot/DarwinBootPkg/Driver/Entry.S
tools="${LLVM_BIN:-$HOME/Library/Android/sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/darwin-x86_64/bin}"
py="${PYTHON:-work/venv/bin/python}"
mkdir -p "$o"
"$py" "$d/config.py"
src=(
 "$lib"/CompilerIntrinsicsLib/memcpy.c
 "$lib"/BaseLib/{SwapBytes16,SwapBytes32,SwapBytes64,CpuDeadLoop,Math64,Unaligned,SafeString,String,LShiftU64,RShiftU64,MultU64x32,MultU64x64,DivU64x32,DivU64x32Remainder,DivU64x64Remainder}.c
 "$lib"/BaseMemoryLib/{MemLibGeneric,MemLibGuid,ScanMem64Wrapper,SetMem,CopyMem,CompareMemWrapper,CopyMemWrapper,ScanMem8Wrapper,SetMemWrapper,ZeroMemWrapper,IsZeroBufferWrapper}.c
 "$lib"/BasePrintLib/{PrintLib,PrintLibInternal}.c
 "$lib"/BaseDebugLibSerialPort/DebugLib.c
 "$lib"/BaseDebugPrintErrorLevelLib/BaseDebugPrintErrorLevelLib.c
 "$lib"/UefiMemoryAllocationLib/MemoryAllocationLib.c
 "$lib"/UefiBootServicesTableLib/UefiBootServicesTableLib.c
 "$lib"/UefiDevicePathLib/{DevicePathUtilities,DevicePathUtilitiesBase,UefiDevicePathLib,DevicePathFromText,DevicePathToText}.c
 "$lib"/UefiRuntimeServicesTableLib/UefiRuntimeServicesTableLib.c
 "$lib"/UefiLib/{UefiLib,UefiLibPrint}.c
 "$lib"/UefiDriverEntryPoint/DriverEntryPoint.c
 "$lib"/BaseLib/AArch64/SwitchStack.S
 "$d"/Glue.c "$d"/Stack.S "$entry"
)
clang -I"$md/Include" -I"$md/Include/AArch64" --target=aarch64-unknown-windows \
  -E -dM -x c -include Base.h /dev/null | grep -E '^#define (ASM_PFX|GCC_ASM_EXPORT|_ASM_TYPE|AARCH64_BTI|_+CONCATENATE)' > "$o/AsmDefs.h"
objs=()
for f in "${src[@]}"; do
  name=$(basename "$f")
  obj="$o/${name%.*}.obj"
  common=(-I"$md/Include" -I"$md/Include/AArch64" -I"$o" --target=aarch64-unknown-windows)
  if [[ "$obj" -nt "$f" && "$obj" -nt "$d/config.py" && "$obj" -nt "$d/build.sh" ]]; then :
  elif [[ "$f" == *.S ]]; then
    clang "${common[@]}" -include "$o/AsmDefs.h" -c "$f" -o "$obj"
  else
    clang "${common[@]}" -include "$o/Fixed.h" -ffreestanding -fno-builtin -fshort-wchar \
      -mgeneral-regs-only -ffunction-sections -fdata-sections -Werror -O2 -c "$f" -o "$obj"
  fi
  objs+=("$obj")
done
inputs=("$fw"/{DarwinBoot-PLR,PlrBoot,PlrEfi,PlrReserve,PlrStream,PlrTree,PlrMedia,Digest,PlrReceipt}.obj)
shasum -a 256 "${inputs[@]}" "${src[@]}" "$o"/{Guids.inc,Fixed.h} "$md/MdePkg.dec" > "$o/inputs.sha256"
"$tools/lld-link" /machine:arm64 /subsystem:efi_boot_service_driver /entry:_ModuleEntryPoint \
  /nodefaultlib /base:0 /timestamp:0 /opt:ref /opt:noicf /wx /map:"$o/DarwinBoot.map" \
  /out:"$o/DarwinBoot.efi" "${inputs[@]}" "${objs[@]}"
"$tools/llvm-readobj" --file-headers --sections --coff-imports --coff-basereloc "$o/DarwinBoot.efi" > "$o/pe.txt"
"$tools/llvm-objdump" -d "$o/DarwinBoot.efi" > "$o/disasm.txt"
shasum -a 256 -c "$o/inputs.sha256" >/dev/null
file "$o/DarwinBoot.efi"
shasum -a 256 "$o/DarwinBoot.efi"
work/uefi-dev/out/host/GenFw -e UEFI_DRIVER -o "$o/DarwinBoot.fw.efi" "$o/DarwinBoot.efi"
cp "$o/DarwinBoot.fw.efi" work/full74/uefi/mu/Binaries/macan/DarwinBoot.fw.efi
