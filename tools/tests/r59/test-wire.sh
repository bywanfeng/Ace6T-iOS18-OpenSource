#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Build the pinned protocol engine and the actual generated MPSS wire in RAM fixtures.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/../../.." && pwd)"
root="$tree"
case "${1:-}" in
  owner|rmtfs-pong|pong-link) test="$1";;
  *) echo "unknown test" >&2; exit 2;;
esac
src="${2:-$root/work/r58-scratch/bridge/sources/pong}"
out="$(mktemp -d)"
cleanup() {
    rm -f "$out"/{PongModemQrtr.cpp,PongModemQrtr.h,PlrMpssGlink.c,PlrMpssGlink.h,core.o,test}
    rmdir "$out"
}
trap cleanup EXIT
python3 -B "$root/port-full74/device/scripts/plr_mpss_link.py" --stage "$out"
python3 -B "$tree/port-full74/device/scripts/plr_mpss_pong.py" --source "$src" --stage "$out"
flags=(-O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all)
xcrun clang -std=c11 "${flags[@]}" -c "$out/PlrMpssGlink.c" -o "$out/core.o"
xcrun clang++ -std=c++17 -fno-exceptions -fno-rtti "${flags[@]}" \
    -I"$root/port-full74/device/package" \
    -I"$root/tools/tests/r58" -I"$out" "$out/PongModemQrtr.cpp" \
    "$here/test-$test.cpp" "$out/core.o" -o "$out/test"
shift
if [[ $# -gt 0 ]]; then shift; fi
"$out/test" "$@"
