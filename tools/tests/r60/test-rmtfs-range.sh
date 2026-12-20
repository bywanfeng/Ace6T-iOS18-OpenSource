#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
set -euo pipefail
cd "$(dirname "$0")/../../.."
ulimit -c 0
out="$(mktemp -d)"
trap 'rm -f "$out/check"; rmdir "$out"' EXIT
"${CXX:-clang++}" -std=c++17 -O1 -Wall -Wextra -Werror -fno-rtti -fno-exceptions \
    -fsanitize=address,undefined -fno-sanitize-recover=all -Iport-full74/device/package \
    tools/tests/r60/test-rmtfs-range.cpp -o "$out/check"
"$out/check"
