#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
tests=tools/tests/r57
kit=port-full74/device/package
out="$(mktemp -d)"
trap 'rm -f "$out/flash" "$out/panel"; rmdir "$out"' EXIT
flags=(-std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer -I"$tests" -I"$kit")
xcrun clang++ "$tests/test-panel.cpp" "${flags[@]}" -o "$out/panel"
"$out/panel"
xcrun clang++ "$kit/PlrFlash.cpp" "$tests/test-flash.cpp" "${flags[@]}" -o "$out/flash"
"$out/flash"
python3 -B "$tests/test-watch.py"
python3 -B "$tests/test-gpu.py"
python3 -B "$tests/test-wifi.py"
