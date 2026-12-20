#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Portable source tests first. --local uses pinned board sources, the C11
# package, and the real, already completed target build. No USB/device calls.
set -euo pipefail
cd "$(dirname "$0")/../../.."
tests=tools/tests/r59
out=$(mktemp -d)
trap 'rm -f "$out/runtime" "$out/snapshot"; rmdir "$out"' EXIT
flags=(-std=c++17 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all
       -fno-rtti -fno-exceptions -Iport-full74/device/package -Itools/tests/r58)
cxx="${CXX:-clang++}"
"$cxx" "${flags[@]}" "$tests/test-runtime.cpp" -pthread -o "$out/runtime"
"$out/runtime"
"$cxx" "${flags[@]}" tools/tests/r58/test-snapshot.cpp -o "$out/snapshot"
"$out/snapshot"
bash "$tests/test-rmtfs-qmi.sh"
python3 -B "$tests/test-radio.py"
python3 -B "$tests/test-evidence.py"
python3 -B tools/check-plr-tftp.py
python3 -B "$tests/test-ipa.py"
if [[ "${1:-}" = --local ]]; then
    py=work/venv/bin/python
    for check in pong-link rmtfs-pong owner; do
        bash "$tests/test-$check.sh"
    done
    "$py" -B "$tests/test-catalog.py"
    "$py" -B tools/check-plr-tftp.py --ota --oem --pong work/r58-scratch/bridge/sources/pong
    "$py" -B tools/plr_ipa.py
    python3 -B tools/check-plr-mpss-link.py
    python3 -B tools/check-plr-pong.py --full
    python3 -B "$tests/test-image.py"
fi
