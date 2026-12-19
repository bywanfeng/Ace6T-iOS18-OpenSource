#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
bin="$HOME/Library/Android/sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/darwin-x86_64/bin"
echo '61c48697583e6a544c6e5d7358e017ad4f9cbe222a7cad84bd7b470d37795ec5  work/ram/src/loader/efi.h' | shasum -a 256 -c -
mkdir -p builds
clang -Iwork/ram/src/loader --target=aarch64-unknown-windows -ffreestanding -fno-builtin -fno-stack-protector -fshort-wchar -mgeneral-regs-only -O2 -Wall -Wextra -Werror -c src/diagnostic/menu.c -o builds/menu.obj
"$bin/lld-link" /machine:arm64 /subsystem:efi_application /entry:efi_main /nodefaultlib /timestamp:0 /out:builds/diagnostic.efi builds/menu.obj
"$bin/llvm-readobj" --file-headers --sections --coff-imports builds/diagnostic.efi >builds/diagnostic.pe.txt
"$bin/llvm-objdump" -d builds/diagnostic.efi >builds/diagnostic.disasm
file builds/diagnostic.efi
shasum -a 256 builds/diagnostic.efi
