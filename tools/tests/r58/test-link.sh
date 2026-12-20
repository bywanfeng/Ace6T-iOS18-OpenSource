#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
out="$(mktemp -d)"
trap 'rm -f "$out/PlrMpssGlink.c" "$out/PlrMpssGlink.h" "$out/core.o" "$out/link"; rmdir "$out"' EXIT
python3 -B port-full74/device/scripts/plr_mpss_link.py --stage "$out"
flags=(-O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all)
xcrun clang -std=c11 "${flags[@]}" -c "$out/PlrMpssGlink.c" -o "$out/core.o"
xcrun clang++ -std=c++17 -fno-exceptions -fno-rtti "${flags[@]}" -Iport-full74/device/package -I"$out" \
    tools/tests/r58/test-link.cpp "$out/core.o" -o "$out/link"
"$out/link"
