#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Offline PLR110 22G100 local diagnostics. No device discovery or submission.
# Uses this port's existing pinned Turnip and bridge build products.
set -euo pipefail
cd "$(dirname "$0")/.."
umask 077
ulimit -c 0
if [[ $# != 0 ]]; then
    echo "usage: bash tools/build-plr-r60.sh" >&2
    exit 2
fi
W=work/full74
S=port-full74/device/scripts
P=work/venv/bin/python
test -x "$P"
export PLR_STAGE_ONLY=1 PLR_TOUCH_IMAGE=1 PLR_VOICE_HAL=0 PLR_MPSS_CLIENT=1
export PLR_ICON_CPU=1 PLR_LOCAL_DIAG=1 GIT_OPTIONAL_LOCKS=0 PYTHONDONTWRITEBYTECODE=1
export PYTHON="$PWD/$P"
# Keep host Python and the pinned project interpreter in the same roles used
# by kernel.sh and compile.sh. The prebuilt dependencies are validated by
# their builders and the FAT is rebuilt after both userspace and XNU.
base=work/r60-scratch
mkdir -p "$base"
log=$(mktemp -d "$base/build-XXXXXXXX")
echo "Build evidence in $log"
before=$(cat "$W/out/pending" 2>/dev/null || true)
run_step() {
    local name=$1
    shift
    echo "$(date -u +%FT%TZ)  $name"
    if ! "$@" >"$log/$name.log" 2>&1; then
        tail -n 14 "$log/$name.log" | cut -c1-200 >&2
        echo "Failed $name. See $log/$name.log" >&2
        return 1
    fi
}
run_step plugin "$P" -B "$S/build-plr-turnip.py" --reuse-turnip --reuse-bridge
run_step userspace "$P" -B "$S/build-plr-userspace.py"
run_step kernel bash "$W/kernel.sh"
run_step fat "$P" -B "$W/payload.py"
run_step loader bash "$W/loader.sh"
run_step heap "$P" -B tools/tests/r60/test-heap.py
run_step mu "$P" -B "$W/mu.py"
run_step firmware bash "$W/compile.sh"
run_step image "$P" -B "$W/pack.py"
test "$(cat "$W/out/pending" 2>/dev/null || true)" = "$before"
cat "$log/image.log"
run_step extract "$P" -B tools/tests/r60/test-image.py
test "$(cat "$W/out/pending" 2>/dev/null || true)" = "$before"
echo "PASS staged $(cat "$W/out/touch-staged"). Offline extraction in $log/extract.log"
