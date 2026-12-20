#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Prepared, independent development tree only. No boot or hardware access.
set -euo pipefail
cd "$(dirname "$0")/.."
umask 077
ulimit -c 0
[[ $# == 0 ]] || { echo "usage: bash tools/build-plr-r62.sh" >&2; exit 2; }
w=work/full74/out
p=work/venv/bin/python
before=$(cat "$w/pending")
[[ "$before" == 9cd56ad020ba9e18 ]] || { echo "Use an independent build with the original offline R59 control." >&2; exit 1; }
export PYTHONDONTWRITEBYTECODE=1 PLR_PROJECT_ROOT="$PWD" PLR_MPSS_CLIENT=1
# Includes the previous release's gates and in-memory 38-part transfer.
bash tools/build-plr-r61.sh
id=$(cat "$w/touch-staged")
[[ "$id" =~ ^[0-9a-f]{16}$ && "$id" != "$before" && "$id" != 27dd9857c1e9f76d ]]
"$p" -B tools/tests/r62/test-image.py > "$w/$id/r62-checks.tmp"
"$p" -B tools/tests/r62/test-copy-arm.py | tee "$w/$id/r62-copy.log"
[[ "$(cat "$w/pending")" == "$before" && "$(cat "$w/touch-staged")" == "$id" ]]
mv "$w/$id/r62-checks.tmp" "$w/$id/r62-checks.json"
echo "PASS isolated R62 $id. No device test."
