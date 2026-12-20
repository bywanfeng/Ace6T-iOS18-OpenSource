#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
out="$(mktemp -d)"
trap 'rm -f "$out/PlrMpssGlink.c" "$out/PlrMpssGlink.h" "$out/core.o" "$out/qmux"; rmdir "$out"' EXIT
python3 -B port-full74/device/scripts/plr_mpss_link.py --stage "$out"
flags=(-O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all)
xcrun clang -std=c11 "${flags[@]}" -c "$out/PlrMpssGlink.c" -o "$out/core.o"
xcrun clang++ -std=c++17 -fno-exceptions -fno-rtti "${flags[@]}" \
    -Iport-full74/device/package -Itools/tests/r58 -I"$out" \
    tools/tests/r58/test-qmux.cpp "$out/core.o" -o "$out/qmux"
"$out/qmux"
