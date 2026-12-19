#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
dest=builds/ramroot
source=packed
prefix=segments
if [[ ${1:-} = --compact ]]; then
 dest=builds/ramroot/compact
 source=compact
 prefix=segments-compact
fi
vr=work/board/ramroot/host/vendor/VerifiedRoot
(cd work/board/ramroot/host && shasum -a 256 -c vendor.sha256)
test "$(git hash-object work/root-src/zstddeclib.c)" = 8519f766d715afc354e52018b6caed0a32406df9
cc=(-I/opt/local/include -I"$vr" -Isrc/ramroot -Iwork/root-src -O2 -std=gnu11 -Wall -Wextra)
clang "${cc[@]}" src/ramroot/{decoder,plr}.c "$vr/verified_root.c" "$dest/plans.c" src/host/segmented.c -L/opt/local/lib -lcrypto -o "$dest/segment-test"
ulimit -c 0
for name in SystemOS OS; do
 dir="packages/ramroot/$(python3 -c "import json;print(json.load(open('reports/$source-$name.json'))['directory'])")"
 "$dest/segment-test" "$name" "$dir/root.zst" "$dir/root.vroot" "packages/ipsw/22G100/$name.raw.dmg" | tee "reports/$prefix-$name.json"
done
