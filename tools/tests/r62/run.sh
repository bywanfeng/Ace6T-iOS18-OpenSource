#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Offline only. The prepared checkout contains fixed sources and local build inputs.
set -euo pipefail
cd "$(dirname "$0")/../../.."
umask 077
ulimit -c 0
export PYTHONDONTWRITEBYTECODE=1 PLR_PROJECT_ROOT="$PWD" PLR_MPSS_CLIENT=1 GIT_OPTIONAL_LOCKS=0
p=work/venv/bin/python
d=tools/tests/r62
tree=port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree
prev=${PLR_R61_TREE:-"../../r61-scratch/isolated/$tree"}
old=${PLR_R61_CAPTURE:-../../../work/full74/out/27dd9857c1e9f76d}
args=()
touch=()
copy=()
audio=()
case "${1:-}" in
    --source)
        [[ $# == 1 ]] || exit 2
        python3 -B "$d/test-source.py"
        python3 -B "$d/test-touch.py" --clock-only
        python3 -B "$d/test-pace.py"
        python3 -B tools/tests/r60/test-ui-lag.py
        echo "PASS R62 source check. No external board, image, capture or hardware checks."
        exit 0
        ;;
    --local)
        test -f "$prev/build/plr-touch/PlrA829.o"
        test -f "$old/xnu-usb.json"
        args=(--abi --control "$prev/build/plr-touch/plr-peripherals")
        touch=(--tree "$prev")
        copy=(--baseline "$prev/build/plr-touch/PlrA829.o")
        audio=(--recipe "$tree/build/plr-touch/build.json")
        ;;
    "") ;;
    *) echo "usage: bash $d/run.sh [--source|--local]" >&2; exit 2 ;;
esac
[[ $# -le 1 ]]
"$p" -B "$d/test-wifi.py" ${args[@]+"${args[@]}"}
"$p" -B "$d/test-join.py"
"$p" -B "$d/test-touch.py" ${touch[@]+"${touch[@]}"}
"$p" -B "$d/test-pace.py"
"$p" -B "$d/test-capture.py"
"$p" -B "$d/test-audio.py" ${audio[@]+"${audio[@]}"}
if [[ $# == 1 ]]; then
    id=$(cat work/full74/out/touch-staged)
    [[ "$id" =~ ^[0-9a-f]{16}$ && "$id" != 27dd9857c1e9f76d ]]
    dest="work/full74/out/$id"
    "$p" -B "$d/test-touch.py" --tree "$tree"
    "$p" -B "$d/test-copy-arm.py" "${copy[@]}"
    "$p" -B "$d/test-bbabort.py"
    "$p" -B "$d/test-respring.py" --capture "$old"
    "$p" -B "$d/test-radio-state.py"
    "$p" -B "$d/test-audio-resources.py" --archive "$old" --archive "$dest" --build
    "$p" -B "$d/test-image.py" | cmp - "$dest/r62-checks.json"
    "$p" -B tools/tests/r60/test-transfer.py --boot "$id"
    test "$id" = "$(cat work/full74/out/touch-staged)"
fi
echo "PASS R62 offline. No hardware result."
