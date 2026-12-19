#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Run from a plain clone without Xcode, firmware, other checkouts or a device."""
import ast
import json
from pathlib import Path
import runpy
import tomllib

if not __debug__:
    raise SystemExit('run without -O')
root = Path(__file__).resolve().parents[3]
board = root/'port-full74/device'
kernel = board/'patches/xnu'
series = [s.strip() for s in (kernel/'series').read_text().splitlines() if s.strip() and not s.startswith('#')]
assert len(series) == len(set(series)) and series[-1] == 'plr-gpu-addon.patch'
for item in series:
    assert Path(item).name == item and (kernel/item).is_file(), item
args = tomllib.loads((board/'board.toml').read_text())['payload']['kernel_args']
assert {'wd=1', 'gpu-addon=1', 'plr-a829-uc=1'} <= set(args)
assert 'plr-torch=1' not in args and not any('BKNoWatchdogs' in a for a in args)
for p in [*board.glob('scripts/*.py'), *root.glob('tools/*.py'), *root.glob('tools/tests/r57/*.py')]:
    ast.parse(p.read_bytes(), filename=str(p))
manifest = json.loads((root/'deps/manifest.json').read_bytes())
pins = manifest['repositories'] + manifest['turnip_stage2']
assert len({p['path'] for p in pins}) == len(pins)
assert manifest['turnip_stage2'] == runpy.run_path(str(root/'tools/gen-manifest.py'))['TURNIP_STAGE2']
for rel in ['work/full74/link/Stack.S', 'work/full74/fw/PlrHandoff.hpp',
            'work/full74/evidence/watchdog-081645/provider.py', 'work/island/driver/PlrVolatileData.cpp',
            'work/volume-owner/board/PlrBoardOwner.cpp', 'work/hid-path/src/TouchRoute.hpp']:
    assert (root/rel).is_file(), rel
volume = runpy.run_path(str(root/'tools/check-d74-volumes.py'))
assert len(volume['media_specs']()) == 38
evidence = json.loads((root/'docs/R57-checks.json').read_bytes())
old, current = evidence['comparison']
image = evidence['image']
assert image['boot'] == current['boot'] == '6e1ef5e93d214c36'
assert old['boot'] == 'f32ca18d2e079845' and old['capture'] == 'correlated'
assert old['runtime']['observations']['ui_sigbus'] == 12
assert old['runtime']['backboardd_intervals_s']['median'] == 53.807
assert current['runtime'] is None and current['capture'] == 'absent'
assert image['sha256'] == current['image'] == evidence['cellular']['image_sha256'] == evidence['power']['image_sha256']
assert current['hardware_acceptance'] == 'unverified' and image['hardware'] == 'untested'
assert image['addon']['bytes'] + image['room'] == 43_007_120
print(f'PASS source and record consistency: {len(series)} patches, {len(pins)} pins, 38 media slots, R57 hardware unverified')
