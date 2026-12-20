#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Local HAL acceptance gate. No binaries are executed. Apple payload stays private."""
import json
import os
from pathlib import Path
import runpy
import struct
import subprocess
import sys

root = Path(__file__).resolve().parents[3]
scripts = root / 'port-full74/device/scripts'
sys.path.insert(0, str(scripts))
from plr_addon_verify import entries
import plr_voice_hal as voice

if not __debug__:
    sys.exit('assertions required')
build = runpy.run_path(str(scripts/'make-plr-addon.py'))['build_blob']
files = voice.collect(root)
assert voice.check(files)
original = [(key, 0o755 if key == voice.EXECUTABLE else 0o644, value) for key, value in files.items()]
assert entries(build(original)[0]) == files
for bad in [original[:-1], original + [('audio/AppleAOPAudioPlugin.driver/Info.plist', 0o644, b'blocked')],
            [(k, m, d + b'x') for k, m, d in original]]:
    try:
        entries(build(bad)[0])
    except ValueError:
        pass
    else:
        raise RuntimeError('unexpected HAL input accepted')
staged = [('audio/Ace6tAudio.driver/Ace6tAudio', 0o755, b'test')]
os.environ['PLR_VOICE_HAL'] = '0'
voice.extend(root, staged)
assert len(staged) == 1
inputs = json.loads((root/'port-full74/loader.json').read_bytes())['trust_modules']['inputs']
cache = Path(next(x for x in inputs if '043-19426-102.' in x)).read_bytes()
assert cache[:4] == bytes.fromhex('30830130') and cache[7:11] == b'IM4P'
version, _, count = struct.unpack_from('<I16sI', cache, 25)
assert version == 2 and 49 + count * 24 == len(cache)
assert sum(cache[n:n+20].hex() == voice.CDHASH for n in range(49, len(cache), 24)) == 1
print('PASS exact 22G100 HAL hashes, stock trust entry, isolation and negative tests')
os.environ['PLR_VOICE_HAL'] = '1'
try:
    voice.extend(root, staged)
except subprocess.CalledProcessError as err:
    assert err.cmd[1:3] == ['--verify', '--strict'] and len(staged) == 1
    print('BLOCKED original voice plugin rejected by host codesign. No optional driver added.')
else:
    assert len(staged) == 4
    print('Original plugin passed host codesign. Runtime audio untested.')
