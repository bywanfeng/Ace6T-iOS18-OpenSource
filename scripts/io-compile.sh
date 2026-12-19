#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
dest=builds/iokit
mkdir -p "$dest"
source_root=work/root-src/IOStorageFamily
storage=work/root-src/storage-abi
python3 work/ios18/ci/scripts/prepare-storage-headers.py --source "$source_root" --revision 1b96f8f04b9dff4dc0277ac43625bf694e62c5aa --output "$storage"
sdk=work/xnu-build/root/System/Library/Frameworks/Kernel.framework
test -f "$sdk/PrivateHeaders/IOKit/IOMemoryDescriptor.h"
flags=(-std=gnu++2b -target arm64e-apple-ios18.6 -isysroot / -O2 -g -fsized-deallocation -fapple-kext -mkernel -fno-c++-static-destructors -fno-builtin -fno-common -fno-modules -nostdinc -isystem "$(clang -print-resource-dir)/include"
  -DKERNEL=1 -DKERNEL_PRIVATE=1 -DXNU_TARGET_OS_IOS -DXNU_PLATFORM_iPhoneOS -D__APPLE_API_PRIVATE -DLIBKERNCPP -DIOKIT -D__MACHO__=1 -D__API__=v4 -I"$storage/include" -I"$sdk/PrivateHeaders" -I"$sdk/Headers" -Iwork/ios18/xnu/EXTERNAL_HEADERS
  -Iwork/board/ramroot/host/vendor/VerifiedRoot -Isrc/ramroot -Isrc/iokit -Wall -Wextra -Wno-unused-parameter -Wno-deprecated-declarations)
function compile_io_source {
  clang++ "${flags[@]}" -c "$1" -o "$dest/$2.o" > "$dest/$2.log" 2>&1 || { head -50 "$dest/$2.log"; return 1; }
  file "$dest/$2.o"
}
compile_io_source "$source_root/IOBlockStorageDevice.cpp" reference
compile_io_source src/iokit/PlrReadOnly.cpp PlrReadOnly
test ! -s "$dest/PlrReadOnly.log" || cat "$dest/PlrReadOnly.log"
ld -r -arch arm64e -platform_version ios 18.6 18.6 -o "$dest/plr-source.o" "$dest/PlrReadOnly.o" builds/ramroot/plr-linked.o
nm -u "$dest/plr-source.o" | LC_ALL=C sort > "$dest/undefined.txt"
wc -l "$dest/undefined.txt"
# Use stock XNU symbol aliases. The reference family base is a separate
# comparison input and is never packaged with Apple's binary storage family.
x=work/xnu-build/build
io=(-r -arch arm64e -platform_version ios 18.6 18.6 -alias_list "$x/obj/DEVELOPMENT_ARM64_T8112/all-alias.exp" -filelist "$x/audit/partial.filelist")
ld "${io[@]}" -o "$dest/baseline.o"
ld "${io[@]}" "$dest/reference.o" "$dest/plr-source.o" -o "$dest/matched.o"
for lane in baseline matched; do
  nm -u "$dest/$lane.o" | LC_ALL=C sort > "$dest/$lane.undefined"
done
python3 scripts/storage-abi.py
