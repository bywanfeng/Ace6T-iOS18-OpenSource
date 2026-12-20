#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
set -euo pipefail
cd "$(dirname "$0")/../../.."
out="$(mktemp -d)"
trap 'rm -f "$out/rmtfs"; rmdir "$out"' EXIT
"${CXX:-clang++}" -std=c++17 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -O1 \
    -fsanitize=address,undefined -fno-sanitize-recover=all -Iport-full74/device/package \
    tools/tests/r59/test-rmtfs-qmi.cpp -o "$out/rmtfs"
"$out/rmtfs"
