#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Host only. --local uses the pinned source, SDKs and an offline R61 stage.
set -euo pipefail
umask 077
ulimit -c 0
cd "$(dirname "$0")/../../.."
export PYTHONDONTWRITEBYTECODE=1 GIT_OPTIONAL_LOCKS=0
test_dir=tools/tests/r61
python=python3
options=()
owner=()
if [[ $# -ne 0 ]]; then
    [[ $# -eq 1 && "$1" = --local ]] || { echo "usage: bash $test_dir/run.sh [--local]" >&2; exit 2; }
    python=work/venv/bin/python
    options=(--local)
    owner=(--local --pong "${PLR_PONG_DIR:-work/r58-scratch/bridge/sources/pong}")
fi
"$python" -B "$test_dir/test-owner-handoff.py" ${owner[@]+"${owner[@]}"}
"$python" -B "$test_dir/test-audio.py" ${options[@]+"${options[@]}"}
"$python" -B "$test_dir/test-continuity.py" ${options[@]+"${options[@]}"}
"$python" -B tools/tests/r60/test-lag.py
"$python" -B "$test_dir/test-pack-observer.py"
"$python" -B "$test_dir/test-space.py"
"$python" -B "$test_dir/test-stall-health.py"
if [[ $# -eq 1 ]]; then
    "$python" -B "$test_dir/test-owner-worker.py" --target
    "$python" -B "$test_dir/test-display-retry.py"
    "$python" -B "$test_dir/test-wifi.py" --local --abi --bound
    "$python" -B "$test_dir/test-ram-pack.py" --capacity
    "$python" -B "$test_dir/test-ram-pack.py" --capacity --tsan
    "$python" -B "$test_dir/test-space.py" --local --tsan
    "$python" -B "$test_dir/test-space-image.py" "$(cat work/full74/out/touch-staged)"
    "$python" -B "$test_dir/test-image.py"
fi
echo "PASS R61 offline tests. No device validation."
