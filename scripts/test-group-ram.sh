#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
umask 077
ulimit -c 0
d=builds/volumes
mkdir -p "$d"
python3 scripts/group-model.py
vr=work/board/ramroot/host/vendor/VerifiedRoot
flags=(-I"$vr" -I"$vr/../RamBlock" -Iwork/data-seed/driver -Isrc/ramroot -Isrc/staging -Isrc/volumes -Iwork/root-src -I"$d" -O2 -Wall -Wextra -Werror)
test "$(git hash-object work/root-src/zstddeclib.c)" = 8519f766d715afc354e52018b6caed0a32406df9
for f in src/ramroot/{decoder,plr}.c "$vr/verified_root.c" builds/ramroot/compact/plans.c src/host/crypto.c; do
  clang -std=gnu11 "${flags[@]}" -I/opt/local/include -c "$f" -o "$d/$(basename "$f").o"
done
clang++ -std=c++17 "${flags[@]}" -DPLR_TEST_GROUP src/host/staging.cpp "$d/"{decoder,plr,verified_root,plans,crypto}.c.o -L/opt/local/lib -lcrypto -o "$d/transfer"
args=(work/data-seed/donor-22G100/data.dbr)
for name in SystemOS OS; do
 dir="packages/ramroot/$(python3 -c "import json; print(json.load(open('reports/compact-$name.json'))['directory'])")"
 args+=("$dir/root.zst" "$dir/root.vroot")
done
"$d/transfer" "${args[@]}" packages/ipsw/22G100/{SystemOS,OS}.raw.dmg | tee "$d/transfer.log"
python3 - <<'PY'
from pathlib import Path as P
import json
meta,rx=map(json.loads,P('builds/volumes/transfer.log').read_text().splitlines())
assert rx==json.loads(P('reports/staging-compact.json').read_text()) and meta['host_readonly_and_max_readonly']==38
meta.update(stage=rx,physical_memory_verified=False,efi_map_verified=False,media_registration_tested=False)
P('reports/group-ram.json').write_text(json.dumps(meta,indent=2)+'\n')
PY
