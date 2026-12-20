#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
set -euo pipefail
cd "$(dirname "$0")/../../.."
out=$(mktemp -d)
trap 'rm -f "$out/icons" "$out/graphic"; rmdir "$out"' EXIT
for check in icons graphic; do
    xcrun --sdk macosx clang -O1 -g0 -Wall -Wextra -Werror -fobjc-arc -fsanitize=address,undefined \
        -fno-sanitize-recover=all -Iport-full74/device/package "tools/tests/r60/test-$check.m" \
        -framework Foundation -framework CoreGraphics -framework ImageIO -o "$out/$check"
    "$out/$check"
done
