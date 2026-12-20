#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check the recorded R63 source, host and reader digests on a source-only tree."""
from hashlib import sha256
import json
from pathlib import Path

root = Path(__file__).resolve().parents[3]
info = json.loads((root / 'docs/R63-checks.json').read_bytes())
if info['release'] != 'R63' or info['boot'] != '24ba9d8c4507be2b':
    raise SystemExit('Expected the R63 24ba9d8c4507be2b record')

def source_path(name):
    if name == 'verify.py':
        return Path('port-full74/verify.py')
    if name == 'volatile/Group.cpp':
        return Path('src/volumes/Group.cpp')
    if name.startswith('volatile/'):
        return Path('work/island/driver') / Path(name).name
    return Path('port-full74/device') / name

expected = {source_path(name): digest for name, digest in info['bound_source_sha256'].items()}
for key, folder in [('host', 'work/full74'), ('readers', 'tools')]:
    expected.update({Path(folder) / name: digest for name, digest in info[key].items()})
if len(expected) != 91:
    raise SystemExit('Incomplete R63 source list')
for name, digest in expected.items():
    path = root / name
    if not path.resolve().is_relative_to(root) or not path.is_file() or sha256(path.read_bytes()).hexdigest() != digest:
        raise SystemExit(f'R63 source does not match: {name}')
print('PASS 91 R63 source and host digests vs docs/R63-checks.json')
