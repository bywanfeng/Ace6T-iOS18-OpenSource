#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
out=builds/iokit/host
mkdir -p "$out"
vr=work/board/ramroot/host/vendor/VerifiedRoot
src=(-I/opt/local/include -I"$vr" -Isrc/ramroot -Iwork/root-src -Isrc/iokit -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer)
test "$(git hash-object work/root-src/zstddeclib.c)" = 8519f766d715afc354e52018b6caed0a32406df9
for f in src/ramroot/{decoder,plr}.c "$vr/verified_root.c" builds/ramroot/plans.c src/host/segmented.c; do
 clang "${src[@]}" -DPLR_REQUEST_TEST -std=gnu11 -c "$f" -o "$out/$(basename "$f").o"
done
clang++ "${src[@]}" -std=c++17 src/host/requests.cpp "$out/"{decoder,plr,verified_root,plans,segmented}.c.o -L/opt/local/lib -lcrypto -o "$out/test-requests"
ulimit -c 0
for name in SystemOS OS; do
 dir="packages/ramroot/$(python3 -c "import json;print(json.load(open('reports/packed-$name.json'))['directory'])")"
 UBSAN_OPTIONS=halt_on_error=1 "$out/test-requests" "$name" "$dir/root.zst" "$dir/root.vroot" "packages/ipsw/22G100/$name.raw.dmg" | tee "reports/requests-$name.json"
done
