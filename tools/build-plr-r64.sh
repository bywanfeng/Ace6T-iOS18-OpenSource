#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Offline only. The R63 command exercises the nested R60/R61 gates.
set -eo pipefail
cd "$(dirname "$0")/.."
source env.sh
set -u
[[ $# == 0 ]] || exit 2
umask 077
export PLR_PROJECT_ROOT="$PWD" PLR_STAGE_ONLY=1 PLR_TOUCH_IMAGE=1 PLR_VOICE_HAL=0
export PLR_ICON_CPU=1 PLR_LOCAL_DIAG=1 PLR_MPSS_CLIENT=1 PYTHONDONTWRITEBYTECODE=1
export GIT_OPTIONAL_LOCKS=0
w=work/full74/out
[[ "$(cat "$w/pending")" == 9cd56ad020ba9e18 ]]
[[ "$(tail -1 port-full74/device/patches/xnu/series)" == plr-gpu-addon.patch ]]
bash tools/build-plr-r63.sh
id=$(cat "$w/touch-staged")
[[ "$id" =~ ^[0-9a-f]{16}$ && "$id" != 24ba9d8c4507be2b ]]
work/venv/bin/python -B tools/tests/r64/test-image.py > "$w/$id/r64-checks.tmp"
[[ "$(cat "$w/pending")" == 9cd56ad020ba9e18 && "$(cat "$w/touch-staged")" == "$id" ]]
mv "$w/$id/r64-checks.tmp" "$w/$id/r64-checks.json"
echo "PASS R64 offline image $id. Hardware unverified."
