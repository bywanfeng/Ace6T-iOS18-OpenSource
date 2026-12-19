#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
d=builds/staging
report=reports/staging.json
plans=builds/ramroot/plans.c
source=packed
if [[ ${1:-} = --compact ]]; then
  d=builds/staging/compact
  plans=builds/ramroot/compact/plans.c
  source=compact
  report=reports/staging-compact.json
fi
mkdir -p "$d"
vr=work/board/ramroot/host/vendor/VerifiedRoot
flags=(-I"$vr" -I"$vr/../RamBlock" -Iwork/data-seed/driver -Isrc/ramroot -Isrc/staging -Iwork/root-src -O2 -Wall -Wextra -Werror)
test "$(git hash-object work/root-src/zstddeclib.c)" = 8519f766d715afc354e52018b6caed0a32406df9
clang++ "${flags[@]}" -std=c++17 -target arm64e-apple-ios18.6 -isysroot / -ffreestanding -mkernel -fno-builtin -nostdinc -isystem "$(clang -print-resource-dir)/include" -c src/staging/receive.cpp -o "$d/receive.arm64e.o"
nm -u "$d/receive.arm64e.o" > "$d/imports.txt"
for f in src/ramroot/{decoder,plr}.c "$vr/verified_root.c" "$plans" src/host/crypto.c; do
  clang -std=gnu11 "${flags[@]}" -I/opt/local/include -c "$f" -o "$d/$(basename "$f").o"
done
clang++ -std=c++17 "${flags[@]}" src/host/staging.cpp "$d/"{decoder,plr,verified_root,plans,crypto}.c.o -L/opt/local/lib -lcrypto -o "$d/staging"
args=(work/data-seed/donor-22G100/data.dbr)
for name in SystemOS OS; do
 dir="packages/ramroot/$(python3 -c "import json; print(json.load(open('reports/$source-$name.json'))['directory'])")"
 args+=("$dir/root.zst" "$dir/root.vroot")
done
ulimit -c 0
"$d/staging" "${args[@]}" packages/ipsw/22G100/{SystemOS,OS}.raw.dmg | tee "$report"
