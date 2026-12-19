#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
umask 077
ulimit -c 0
d=builds/volumes
mkdir -p "$d"
python3 scripts/group-model.py
vendor=work/board/ramroot/host/vendor
flags=(-I"$vendor/VerifiedRoot" -I"$vendor/ShengUfs" -Iwork/data-seed/driver -Isrc/ramroot -Isrc/staging -Isrc/volumes -I"$d" -O1 -Wall -Wextra -Werror)
clang -std=gnu11 "${flags[@]}" -c builds/ramroot/compact/plans.c -o "$d/test-plans.o"
for mode in regular sanitized; do
  if [[ $mode == sanitized ]]; then flags+=(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer); fi
  clang++ -std=c++17 "${flags[@]}" src/host/group-test.cpp "$d/test-plans.o" -o "$d/test-$mode"
  "$d/test-$mode" | tee "$d/test-$mode.json"
done
cmp "$d/test-regular.json" "$d/test-sanitized.json"
cp "$d/test-sanitized.json" reports/group-policy.json
