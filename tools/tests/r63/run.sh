#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Reproducible R63 qualification, no phone, boot or volume mounts.
set -eo pipefail
cd "$(dirname "$0")/../../.."
source env.sh
set -u
umask 077
ulimit -c 0
export PYTHONDONTWRITEBYTECODE=1 PLR_PROJECT_ROOT="$PWD" GIT_OPTIONAL_LOCKS=0
export PLR_STAGE_ONLY=1 PLR_TOUCH_IMAGE=1 PLR_VOICE_HAL=0 PLR_ICON_CPU=1 PLR_LOCAL_DIAG=1 PLR_MPSS_CLIENT=1
d=tools/tests/r63
[[ $# == 1 ]] || exit 2
case "$1" in
  --source)
    python3 -B "$d/test-source.py"
    python3 -B "$d/test-log.py"
    python3 -B "$d/test-ui.py"
    python3 -B "$d/test-wifi.py" --source
    python3 -B tools/tests/r61/test-stall-health.py
    python3 -B tools/tests/r62/test-touch.py --clock-only
    python3 -B tools/tests/r62/test-pace.py
    echo "PASS source digests and synthetic checks. No hardware evidence."
    ;;
  --local)
    p=work/venv/bin/python
    id=$(cat work/full74/out/touch-staged)
    [[ "$id" =~ ^[0-9a-f]{16}$ && "$id" != f4aff8b5186474d0 ]]
    dest="work/full74/out/$id"
    tree=port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree
    old=${PLR_R62_ROOT:-../../r62-scratch/isolated}
    "$p" -B "$d/test-wifi.py" --control "$old/$tree/build/plr-touch/plr-peripherals"
    "$p" -B "$d/test-log.py" --old "$old"
    for t in audio audio-efi audio-worker pipeline ui observers; do "$p" -B "$d/test-$t.py"; done
    for t in progress live instruments session lag swipe ui-wait ram-observer bootresult run-view host-output; do
        "$p" -B "tools/tests/r60/test-$t.py"
    done
    "$p" -B tools/tests/r60/test-ui-stream.py --load
    "$p" -B tools/tests/r60/test-usb-log.py --objects --tree "$PWD/$tree"
    for t in stall-health space pack-observer continuity owner-handoff; do "$p" -B "tools/tests/r61/test-$t.py"; done
    bash tools/tests/r60/test-ramdisk.sh --capacity
    "$p" -B tools/tests/r61/test-ram-pack.py --capacity
    for t in join touch pace audio wifi; do "$p" -B "tools/tests/r62/test-$t.py"; done
    "$p" -B tools/tests/r62/test-audio-resources.py --archive "$dest" --build
    "$p" -B "$d/test-image.py" | cmp - "$dest/r63-checks.json"
    [[ "$(cat work/full74/out/touch-staged)" == "$id" ]]
    echo "PASS R63 offline checks $id. Not a device result."
    ;;
  *) exit 2 ;;
esac
