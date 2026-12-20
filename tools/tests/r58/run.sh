#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
out="$(mktemp -d)"
trap 'rm -f "$out/test"; rmdir "$out"' EXIT
for name in snapshot mpss rmtfs; do
    xcrun clang++ -std=c++17 -O1 -g0 -fno-exceptions -fno-rtti -Wall -Wextra -Werror \
        -fsanitize=address,undefined -fno-sanitize-recover=all -Iport-full74/device/package \
        "tools/tests/r58/test-$name.cpp" -o "$out/test"
    "$out/test"
done
xcrun clang -std=c11 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -fno-sanitize-recover=all -Iport-full74/device/package tools/tests/r58/test-privacy.c -o "$out/test"
"$out/test"
for name in bus observation wlan-log report; do
    python3 -B "tools/tests/r58/test-$name.py"
done
python3 -B tools/tests/r58/test_plr_mpss_memory.py
python3 -B tools/check-plr-mcfg.py
if [[ "${1:-}" = --local ]]; then
    bash tools/tests/r58/test-link.sh
    bash tools/tests/r58/test-qmux.sh
    python3 -B tools/tests/r58/test-privacy.py
    python3 -B tools/tests/r58/test-voice.py
fi
