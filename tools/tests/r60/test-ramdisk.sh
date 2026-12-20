#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
set -euo pipefail
cd "$(dirname "$0")/../../.."
ulimit -c 0
t=$(mktemp -d)
trap 'rm -f "$t/test"; rmdir "$t"' EXIT
seed=packages/d74ap/data/data.dbr
host=work/board/ramroot/host/vendor
opts=(-std=c++17 -g0 -O2 -Wall -Wextra -Werror -I"$host/VerifiedRoot" -I"$host/RamBlock")
if [ "${1:-}" = --compare ]; then
  shift
  xcrun clang++ "${opts[@]}" -DPLR_R59_BASELINE -Iwork/full74/out/9cd56ad020ba9e18/source/volatile \
    tools/tests/r60/test-ramdisk.cpp -o "$t/test"
  "$t/test" "$seed" "$@"
fi
sanitizers=(-fsanitize=address,undefined -fno-sanitize-recover=all)
if [ "${1:-}" = --tsan ]; then
  shift
  sanitizers=(-fsanitize=thread)
  export TSAN_OPTIONS=halt_on_error=1
fi
xcrun clang++ "${opts[@]}" "${sanitizers[@]}" \
    -Iwork/island/driver tools/tests/r60/test-ramdisk.cpp -o "$t/test"
"$t/test" "$seed" "$@"
