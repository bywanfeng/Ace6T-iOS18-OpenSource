#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Reproducible R64 qualification, no phone, boot or volume mounts.
set -eo pipefail
cd "$(dirname "$0")/../../.."
source env.sh
set -u
umask 077
ulimit -c 0
export PYTHONDONTWRITEBYTECODE=1 PLR_PROJECT_ROOT="$PWD" GIT_OPTIONAL_LOCKS=0
export PLR_STAGE_ONLY=1 PLR_TOUCH_IMAGE=1 PLR_VOICE_HAL=0 PLR_ICON_CPU=1 PLR_LOCAL_DIAG=1 PLR_MPSS_CLIENT=1
d=tools/tests/r64
[[ $# == 1 ]] || exit 2
case "$1" in
  --source)
    python3 -B "$d/test-source.py"
    for t in station bootstrap domain observers; do python3 -B "$d/test-$t.py"; done
    python3 -B "$d/test-net.py" --source
    python3 -B tools/tests/r63/test-log.py
    python3 -B tools/tests/r63/test-ui.py
    python3 -B tools/tests/r63/test-wifi.py --source
    python3 -B tools/tests/r61/test-stall-health.py
    python3 -B tools/tests/r62/test-touch.py --clock-only
    python3 -B tools/tests/r62/test-pace.py
    echo "PASS source digests and synthetic checks. No hardware evidence."
    ;;
  --local)
    p=work/venv/bin/python
    id=$(cat work/full74/out/touch-staged)
    [[ "$id" =~ ^[0-9a-f]{16}$ && "$id" != 24ba9d8c4507be2b ]]
    dest="work/full74/out/$id"
    tree=port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree
    old=${PLR_R62_ROOT:-../../r62-scratch/isolated}
    baseline=${PLR_R63_ROOT:-../../r63-scratch/isolated}
    "$p" -B "$d/test-net.py" --control "$baseline/$tree/build/plr-touch/plr-peripherals"
    "$p" -B "$d/test-station.py" --local
    "$p" -B "$d/test-bootstrap.py" --local
    "$p" -B "$d/test-webkit.py"
    "$p" -B "$d/test-domain.py" --local
    "$p" -B "$d/test-dsp.py" --recipe "$tree/build/plr-touch/build.json"
    "$p" -B "$d/test-play-arm.py" --recipe "$tree/build/plr-touch/build.json"
    for t in play dsp-worker dsp-play observers; do "$p" -B "$d/test-$t.py"; done
    "$p" -B tools/tests/r63/test-wifi.py --control "$old/$tree/build/plr-touch/plr-peripherals"
    "$p" -B tools/tests/r63/test-log.py --old "$old"
    # R63 worker assumes six inputs. test-dsp-worker above covers the current eight.
    for t in audio audio-efi pipeline ui observers; do "$p" -B "tools/tests/r63/test-$t.py"; done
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
    "$p" -B "$d/test-image.py" | cmp - "$dest/r64-checks.json"
    [[ "$(cat work/full74/out/touch-staged)" == "$id" ]]
    echo "PASS R64 offline checks $id. Hardware unverified."
    ;;
  *) exit 2 ;;
esac
