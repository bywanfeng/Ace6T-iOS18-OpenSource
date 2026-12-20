#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Offline PLR110 / D74AP. Run only in the independent development tree.
set -euo pipefail
cd "$(dirname "$0")/.."
umask 077
ulimit -c 0
[[ $# == 0 ]] || { echo "usage: bash tools/build-plr-r61.sh" >&2; exit 2; }
w=work/full74
p=work/venv/bin/python
export PYTHONDONTWRITEBYTECODE=1 GIT_OPTIONAL_LOCKS=0
export PLR_PROJECT_ROOT="$PWD" PLR_STAGE_ONLY=1 PLR_TOUCH_IMAGE=1 PLR_VOICE_HAL=0 PLR_MPSS_CLIENT=1
export PLR_ICON_CPU=1 PLR_LOCAL_DIAG=1
test -x "$p"
before=$(cat "$w/out/pending")
[[ "$before" = 9cd56ad020ba9e18 ]] || { echo "Review the changed device baseline before R61" >&2; exit 1; }
# Keep the exact R60 preflight gates. Refuse to reuse a previous build's
# receipt for the new worker, PMIC, RAM disk, userspace probe and readers.
bash tools/build-plr-r60.sh
id=$(cat "$w/out/touch-staged")
[[ "$id" =~ ^[0-9a-f]{16}$ && "$id" != "$before" ]]
dest="$w/out/$id"
"$p" -B tools/tests/r61/test-image.py > "$dest/r61-checks.tmp"
"$p" -B tools/tests/r60/test-transfer.py --boot "$id" | tee "$dest/r61-transfer.log"
[[ "$(cat "$w/out/pending")" = "$before" && "$(cat "$w/out/touch-staged")" = "$id" ]]
mv "$dest/r61-checks.tmp" "$dest/r61-checks.json"
echo "PASS R61 isolated image $id. No device validation."
