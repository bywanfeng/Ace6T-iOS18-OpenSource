#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
dest="$PWD/builds/objects"
mkdir -p "$dest"
sdk="$(xcrun --sdk macosx --show-sdk-path)"
flags=(-target arm64e-apple-ios18.6 -isysroot / -ffreestanding -mkernel -fno-modules -nostdinc -isystem "$(clang -print-resource-dir)/include" -Ilibkern -Iosfmk -IEXTERNAL_HEADERS -Ibsd -Ipexpert -I"$sdk/System/Library/Frameworks/Kernel.framework/Headers" -DKERNEL=1 -DKERNEL_PRIVATE=1 -DXNU_KERNEL_PRIVATE=1 -D__APPLE_API_PRIVATE -DXNU_TARGET_OS_IOS)
(
 cd work/ios18/xnu
 test "$(git rev-parse HEAD)" = 43a90889846e00bfb5cf1d255cdc0a701a1e05a4
 for f in libkern/zlib/adler32.c libkern/zlib/compress.c libkern/zlib/z_crc32.c osfmk/arm64/WKdmData.s osfmk/arm64/strnlen.s osfmk/arm64/memcmp_zero.s; do
  kind=c; if [[ "$f" = *.s ]]; then kind=assembler-with-cpp; fi
  clang "${flags[@]}" -x "$kind" -c "$f" -o "$dest/$(basename "$f").o"
 done
)
board="$PWD/work/board/pinned/UniXNU-ace6t-ios27/board"
python3 "$board/scripts/embed-a829-firmware.py" --directory device/gpu --output builds/a829.s
clang -target arm64e-apple-ios18.6 -isysroot / -c builds/a829.s -o "$dest/a829.o"
clang -std=c11 -Wall -Wextra -O1 -fsanitize=address,undefined "$board/tests/test_s3910_touch_report.c" "$board/package/S3910TouchReport.c" -o "$dest/test_touch"
clang++ -std=c++17 -Wall -Wextra -O1 -fsanitize=address,undefined "$board/tests/test_hid_touch_report.cpp" -o "$dest/test_hid"
"$dest/test_touch" && echo 'S3910 PASS'
"$dest/test_hid" && echo 'HID PASS'
(
 cd work/ios18/xnu
 clang "${flags[@]}" -c "$board/package/S3910TouchReport.c" -o "$dest/S3910TouchReport.o"
)
file "$dest"/*.o
