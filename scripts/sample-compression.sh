#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
d=builds/placement
mkdir -p "$d"
clang++ -std=c++17 -O2 -I/opt/local/include -Iwork/board/ramroot/host src/host/measure-sample.cpp -L/opt/local/lib -lzstd -o "$d/sample"
for level in 3 9 15 19; do
 pids=()
 for name in SystemOS OS; do
   "$d/sample" "$name" "packages/ipsw/22G100/$name.raw.dmg" "$level" >"$d/sample-$name-$level.json" &
   pids+=("$!")
 done
 for pid in "${pids[@]}"; do wait "$pid"; done
 cat "$d/sample-SystemOS-$level.json" "$d/sample-OS-$level.json"
done
