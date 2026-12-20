#!/bin/bash
set -euo pipefail
umask 077
cd "$(dirname "$0")/../.."
d=work/full74
py="${PYTHON:-work/venv/bin/python}"
rm -f "$d/link/out/plr-loader.json"
"$py" -B "$d/darwin.py"
f="$d/fw"
o="$f/obj"
inc=work/uefi-dev/staging/uefi/mu/Mu_Basecore/MdePkg/Include
mkdir -p "$o"
flags=(-I"$f" -I"$inc" -I"$inc/AArch64" --target=aarch64-unknown-windows -ffreestanding -fno-builtin -fno-stack-protector -fshort-wchar -mgeneral-regs-only -O2 -Wall -Wextra -Werror)
# The handoff and receipts include headers outside fw/. Rebuild all nine
# objects together and keep the compiler's transitive dependency list.
clang++ -Iwork/board/pinned/Adreno740 "${flags[@]}" -MMD -MF "$o/Digest.d" -fno-exceptions -fno-rtti -std=c++17 -c "$f/Digest.cpp" -o "$o/Digest.obj"
for src in PlrEfi PlrReserve PlrTree PlrStream PlrBoot PlrMedia PlrReceipt DarwinBoot-PLR; do
    obj="$o/$src.obj"
    clang -DPLR_DIRECT_USB "${flags[@]}" -MMD -MF "$o/$src.d" -Iwork/ios18/ci/package/UniXNUPkg/Include -Iwork/board/pinned/DarwinBoot/DarwinBootPkg/Driver -Iport-full74/device/package -c "$f/$src.c" -o "$obj"
done
bash "$d/link/build.sh"
"$py" -B "$d/plrloader.py"
