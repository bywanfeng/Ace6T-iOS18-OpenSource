#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
dest="$PWD/builds/ramroot"
sdk="$(xcrun --sdk macosx --show-sdk-path)"
vr=work/board/ramroot/host/vendor/VerifiedRoot
x=work/ios18/xnu
test "$(git hash-object work/root-src/zstddeclib.c)" = 8519f766d715afc354e52018b6caed0a32406df9
flags=(-O2 -std=c11 -ffreestanding -fno-common -fno-builtin -I"$vr" -Isrc/ramroot -Iwork/root-src)
kern=(-target arm64e-apple-ios18.6 -isysroot / -mkernel -fno-modules -nostdinc -isystem "$(clang -print-resource-dir)/include" -I"$x/libkern" -I"$x/osfmk" -I"$x/EXTERNAL_HEADERS" -I"$x/bsd" -I"$x/pexpert" -I"$sdk/System/Library/Frameworks/Kernel.framework/Headers" -DKERNEL=1 -DKERNEL_PRIVATE=1 -DXNU_KERNEL_PRIVATE=1 -D__APPLE_API_PRIVATE -DXNU_TARGET_OS_IOS)
for f in src/ramroot/*.c "$dest/plans.c" "$vr/verified_root.c" work/board/ramroot/VerifiedRoot/adapters/xnu_crypto.c; do
 base="$(basename "$f" .c)"
 echo "$base"
 clang "${flags[@]}" "${kern[@]}" -c "$f" -o "$dest/$base.arm64e.o" >"$dest/$base.cc.log" 2>&1 || { head -26 "$dest/$base.cc.log"; exit 1; }
 file "$dest/$base.arm64e.o"; nm -u "$dest/$base.arm64e.o" |head -18
done
libtool -static -o "$dest/libPlrRoot.a" "$dest/"{decoder,verified_root,xnu_crypto,plr,plans}.arm64e.o
ld -r -arch arm64e -platform_version ios 18.6 18.6 -o "$dest/plr-linked.o" "$dest/"{decoder,verified_root,xnu_crypto,plr,plans}.arm64e.o
nm -u "$dest/plr-linked.o" |tee "$dest/undefined.txt"
