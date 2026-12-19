#!/bin/bash
set -euo pipefail
umask 077
cd "$(dirname "$0")/../.."
d=work/full74
python3 -B "$d/darwin.py"
f="$d/fw"
o="$f/obj"
inc=work/uefi-dev/staging/uefi/mu/Mu_Basecore/MdePkg/Include
mkdir -p "$o"
flags=(-I"$f" -I"$inc" -I"$inc/AArch64" --target=aarch64-unknown-windows -ffreestanding -fno-builtin -fno-stack-protector -fshort-wchar -mgeneral-regs-only -O2 -Wall -Wextra -Werror)
if [[ ! -e "$o/Digest.obj" || "$f/Digest.cpp" -nt "$o/Digest.obj" ]]; then
    clang++ -Iwork/board/pinned/Adreno740 "${flags[@]}" -fno-exceptions -fno-rtti -std=c++17 -c "$f/Digest.cpp" -o "$o/Digest.obj"
fi
for src in PlrEfi PlrReserve PlrTree PlrStream PlrBoot PlrMedia PlrReceipt DarwinBoot-PLR; do
    obj="$o/$src.obj"
    if [[ -s "$obj" && ! "$f/$src.c" -nt "$obj" && ! "$d/loader.sh" -nt "$obj" && -z "$(find "$f" -maxdepth 1 \( -name '*.h' -o -name '*.inc' \) -newer "$obj" -print -quit)" ]]; then continue; fi
    clang -DPLR_DIRECT_USB "${flags[@]}" -Iwork/ios18/ci/package/UniXNUPkg/Include -Iwork/board/pinned/DarwinBoot/DarwinBootPkg/Driver -c "$f/$src.c" -o "$obj"
done
bash "$d/link/build.sh"
