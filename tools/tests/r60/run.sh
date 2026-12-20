#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Offline only. The default requires macOS, Clang and Python. --local also
# needs the pinned source, C11, 22G100, old captures and the built image.
set -euo pipefail
cd "$(dirname "$0")/../../.."
umask 077
ulimit -c 0
export GIT_OPTIONAL_LOCKS=0 PYTHONDONTWRITEBYTECODE=1
d=tools/tests/r60
python=python3
local_checks=0
if [[ $# != 0 ]]; then
    if [[ $# != 1 || "$1" != --local ]]; then
        echo "usage: bash $d/run.sh [--local]" >&2
        exit 2
    fi
    local_checks=1
    python=work/venv/bin/python
    test -x "$python"
fi
count=0
check_plr_group() {
    echo "=== $*"
    "$@"
    count=$((count+1))
}
check_plr_test() {
    local unit=$1
    shift
    check_plr_group "$python" -B "$d/test-$unit.py" "$@"
}
check_plr_test trap
check_plr_test ui-wait
check_plr_test host-output
check_plr_test live
check_plr_test instruments
check_plr_test ram-observer
check_plr_group bash "$d/test-rmtfs-range.sh"
check_plr_group bash "$d/test-icons.sh"
check_plr_group bash "$d/test-lcs.sh"
if [[ $local_checks = 0 ]]; then
    check_plr_test trap-host
    check_plr_test peers
    check_plr_test radio-map
    check_plr_test c11-memshare
    for unit in bootresult session progress run-view swipe gpu-clients present ui-lag dhcp-parent namer wifi mpss fifo cell-stream; do
        check_plr_test "$unit"
    done
else
    check_plr_test trap-host --archives
    check_plr_test peers --local
    check_plr_test radio-map --local
    check_plr_test heap
    check_plr_test audio --target
    check_plr_test graphic-source --catalog
    check_plr_test c11-resources --local
    check_plr_test c11-memshare --local --target
    check_plr_test bootresult --local
    check_plr_test session --local
    check_plr_test progress --local
    check_plr_test run-view --archives --large
    check_plr_test swipe --local
    check_plr_test gpu-clients --local
    check_plr_test present --local
    check_plr_test ui-lag --objects
    check_plr_test dhcp-parent --objects
    check_plr_test namer --target
    check_plr_test wifi --local --abi
    check_plr_test mpss --local
    check_plr_test owner --legacy
    check_plr_test fifo --local
    check_plr_test cell-stream --local --stress
    check_plr_test ui-stream --load
    check_plr_test threads
    check_plr_test leaf-clean --verify-stage
    check_plr_test usb-log --objects --tsan
    check_plr_test portrait-reflection --target
    check_plr_group bash "$d/test-ramdisk.sh" --compare --capacity
    check_plr_group bash "$d/test-ramdisk.sh" --tsan --capacity
    check_plr_test c11 --local --target --archive work/full74/out/9cd56ad020ba9e18
    check_plr_test image
fi
echo "PASS R60 $count offline groups (local=$local_checks). No device validation."
