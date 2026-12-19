#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
umask 077
d="$PWD"
project="$(cd ../.. && pwd)"
export WORKSPACE="$d/uefi/mu"
export EDK_TOOLS_PATH="$project/work/mu-tools/edk2/BaseTools"
export CONF_PATH="$d/conf"
export PACKAGES_PATH="$WORKSPACE:$WORKSPACE/Platforms/OnePlus:$WORKSPACE/Silicon/Qualcomm:$WORKSPACE/Silicon/Silicium:$WORKSPACE/Common/Mu:$WORKSPACE/Common/Mu_OEM_Sample:$WORKSPACE/Mu_Basecore"
export CLANG_BIN="$HOME/Library/Android/sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/darwin-x86_64/bin/"
export PATH="$EDK_TOOLS_PATH/BinWrappers/PosixLike:$EDK_TOOLS_PATH/Source/C/bin:$CLANG_BIN:$PATH"
export PYTHON_COMMAND=python3 PYTHONDONTWRITEBYTECODE=1 SOURCE_DATE_EPOCH=1797386400
export PYTHONPATH="$EDK_TOOLS_PATH/Source/Python"
mkdir -p "$CONF_PATH" "$d/logs" "$d/tmp"
export TMPDIR="$d/tmp"
for f in build_rule tools_def; do
  cmp -s "$WORKSPACE/Conf/$f.txt" "$CONF_PATH/$f.txt" || cp "$WORKSPACE/Conf/$f.txt" "$CONF_PATH/$f.txt"
done
for f in target; do
  if [[ ! -e "$CONF_PATH/$f.txt" ]]; then cp "$EDK_TOOLS_PATH/Conf/$f.template" "$CONF_PATH/$f.txt"; fi
done
cd "$WORKSPACE"
python3 "$EDK_TOOLS_PATH/Source/Python/build/build.py" -p Platforms/OnePlus/macanPkg/macan.dsc -a AARCH64 -t CLANGPDB -b DEBUG -n 6 -D FD_BASE=0xA7100000 -D FD_SIZE=0x300000 -D FD_BLOCKS=768 -D ENABLE_SECUREBOOT=0 -y "$d/logs/build-report.txt" -Y PCD -Y LIBRARY -Y FLASH -Y DEPEX -Y BUILD_FLAGS "$@" > "$d/logs/build.log" 2>&1 || { tail -25 "$d/logs/build.log"; exit 1; }
tail -12 "$d/logs/build.log"
