# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Keep optional local ADT test strings out of the shared board profile."""
import json
import tomllib


def adt_board(profile, local, stage):
    if not local.exists():
        return profile
    values = tomllib.loads(local.read_text())
    fields = ('serial-number', 'IOPlatformSerialNumber', 'mlb-serial-number')
    if set(values) != set(fields) or any(
        not isinstance(v, str) or not v.isascii() or not v.isalnum() or len(v) > 32
        for v in values.values()
    ) or values[fields[0]] != values[fields[1]]:
        raise ValueError('Invalid local ADT test strings')
    marker = '[adt.root.string]\n'
    text = profile.read_text()
    if text.count(marker) != 1:
        raise ValueError('Expected one ADT root string table')
    rows = ''.join(f'{key} = {json.dumps(values[key])}\n' for key in fields)
    merged = text.replace(marker, marker + rows)
    tomllib.loads(merged)
    output = stage / 'board.toml'
    with output.open('x') as f:
        f.write(merged)
    return output
