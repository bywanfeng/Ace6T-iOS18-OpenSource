#!/bin/bash
set -euo pipefail
k=.cache/fakeroot/System/Library/Frameworks/Kernel.framework/Versions/A
mkdir -p build/firehose .cache/fakeroot/usr/local/lib/kernel
clang -target arm64e-apple-ios18.6 -isysroot / -std=gnu11 -Os -g -mkernel -nostdinc -Wno-packed \
  -DKERNEL=1 -DDISPATCH_USE_DTRACE=0 -DOS_ATOMIC_CONFIG_MEMORY_ORDER_DEPENDENCY=1 \
  -DOS_ATOMIC_CONFIG_STARVATION_FREE_ONLY=0 \
  -Irefer/libdispatch -I"$k/PrivateHeaders" -I"$k/Headers" \
  -I.cache/fakeroot/usr/local/include/os -I.cache/fakeroot/usr/local/include/firehose \
  -I.cache/fakeroot/usr/include -I.cache/fakeroot/usr/local/include -I.cache/xnu-work/EXTERNAL_HEADERS -idirafter "$(xcrun --sdk macosx --show-sdk-path)/usr/include" \
  -c refer/libdispatch/src/firehose/firehose_buffer.c -o build/firehose/firehose_buffer.o
xcrun libtool -static -o .cache/fakeroot/usr/local/lib/kernel/libfirehose_kernel.a build/firehose/firehose_buffer.o
xcrun lipo -info .cache/fakeroot/usr/local/lib/kernel/libfirehose_kernel.a
otool -l build/firehose/firehose_buffer.o | grep -A5 LC_BUILD_VERSION
