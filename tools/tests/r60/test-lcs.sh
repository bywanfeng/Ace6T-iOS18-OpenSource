#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Uses the macOS Objective-C runtime with synthetic file and LS records only.
set -euo pipefail
cd "$(dirname "$0")/../../.."
build=$(mktemp -d)
trap 'rm -f "$build/test-lcs" "$build/test-lcs-detail"; rmdir "$build"' EXIT
for name in test-lcs test-lcs-detail; do
    xcrun --sdk macosx clang -O1 -Wall -Wextra -Werror -fobjc-arc \
        -fsanitize=address,undefined -fno-sanitize-recover=all \
        -Iport-full74/device/package "tools/tests/r60/$name.m" \
        -framework Foundation -o "$build/$name"
    "$build/$name"
done

python3 -B - <<'PY'
import runpy
Filter = runpy.run_path('work/full74/plrlogprivacy.py')['Filter']
cases = 0
for prefix in (b'', b'FXLOG   126.100 ace6t-touch-state[73] '):
    for body in (
        b'PLR LCS v1 sample=0 item=0 files=15 path=31 ext=4 parent=1 host=4 member=3 err=0',
        b'PLR LCS v1 sample=2 item=2 files=15 path=63 ext=5 parent=5 host=5 member=4 err=255',
        b'PLR LCS v1 sample=1 item=1 files=0 path=0 ext=0 parent=0 host=0 member=0 err=1',
    ):
        line = prefix + body + b'\n'
        for i in range(len(line) + 1):
            f = Filter()
            if f.push(line[:i]) + f.push(line[i:]) != line:
                raise SystemExit('R60 LCS metric lost in host log filtering')
            cases += 1
print(f'PASS R60 LCS console and FXLOG split cases: {cases}')
PY
