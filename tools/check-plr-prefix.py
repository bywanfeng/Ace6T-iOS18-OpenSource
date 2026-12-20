#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Inspect a stopped, interrupted local capture without changing its receipts.

Only the last matching raw-byte prefix has a preexisting SHA-256. Report a
longer chain of complete timing rows separately from the unindexed tail.
This is not a verifier of an image, a handset, or a successful terminal state.
"""
import argparse
from contextlib import contextmanager
from datetime import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import sys

WORK = Path(__file__).resolve().parents[1] / 'work'
CAP = 32 * 1024**3
OLD_LOCAL_CAP = 512 * 1024**2
MAX_ROW = 512


class Invalid(ValueError):
    """Only fixed error codes can be emitted."""


def require(condition, reason):
    if not condition:
        raise Invalid(reason)


def signature(info):
    return info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns


@contextmanager
def private_file(folder, name, maximum):
    path = folder / name
    info = path.lstat()
    require(stat.S_ISREG(info.st_mode) and info.st_size <= maximum, 'file_type_or_size')
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    with os.fdopen(fd, 'rb') as handle:
        require(signature(info) == signature(os.fstat(fd)), 'file_changed')
        yield handle, info.st_size
        require(signature(info) == signature(os.fstat(fd)) == signature(path.lstat()), 'file_changed')


def unique(pairs):
    result = {}
    for k, v in pairs:
        require(k not in result, 'duplicate_field')
        result[k] = v
    return result


def clock(value):
    t = datetime.fromisoformat(value)
    require(t.tzinfo is not None, 'missing_timezone')
    return t


def inspect(folder, *, scope=WORK):
    """The optional alternate scope is used with private synthetic fixtures."""
    p = Path(folder).absolute()
    base = Path(scope).absolute()
    require(p.is_relative_to(base) and '..' not in p.parts and re.fullmatch('[a-f0-9]{16}', p.name), 'scope')
    require(stat.S_ISDIR(base.lstat().st_mode), 'not_directory')
    for name in p.relative_to(base).parts:
        base /= name
        require(stat.S_ISDIR(base.lstat().st_mode), 'not_directory')
    with private_file(p, 'xnu-usb.json', 8 * 1024**2) as (mf, meta_size), \
            private_file(p, 'xnu.log', CAP) as (raw, size), \
            private_file(p, 'xnu-rx.jsonl', MAX_ROW * size) as (rx, _):
        meta = json.loads(mf.read(meta_size), object_pairs_hook=unique)
        require(isinstance(meta, dict) and meta.get('privacy') == 'plr-local-ui-v1'
                and meta.get('boot_id') == p.name and type(meta.get('redacted_lines')) is int
                and meta['redacted_lines'] == 0 and type(meta.get('byte_limit')) is int
                and meta['byte_limit'] in (OLD_LOCAL_CAP, CAP)
                and meta.get('state') in ('receiving', 'collector-error'), 'no_interrupted_checkpoint')
        n = meta.get('bytes')
        require(type(n) is int and 0 < n <= size <= meta['byte_limit']
                and re.fullmatch('[a-f0-9]{64}', meta['sha256']), 'bad_checkpoint')
        sha = hashlib.sha256()
        previous = last = None
        offset = read_count = 0
        checkpoint = False
        reason = None
        while entry := rx.readline(MAX_ROW + 1):
            if len(entry) > MAX_ROW or not entry.endswith(b'\n'):
                reason = 'partial_or_long_index_row'
                break
            try:
                row = json.loads(entry, object_pairs_hook=unique)
                require(isinstance(row, dict) and set(row) == {'offset', 'size', 'received', 'monotonic_ns'},
                        'index_fields')
                length, tick, stamp = row['size'], row['monotonic_ns'], clock(row['received'])
                require(all(type(v) is int for v in (length, tick, row['offset']))
                        and 0 < length <= 65536 and row['offset'] == offset and tick > 0
                        and offset + length <= size, 'index_span')
                if previous is None:
                    require(row['received'] == meta.get('first_byte'), 'first_timestamp')
                else:
                    require(tick > previous and stamp >= last, 'index_order')
            except (ValueError, TypeError, KeyError, OverflowError, RecursionError):
                reason = 'invalid_index_row'
                break
            buf = raw.read(length)
            require(len(buf) == length, 'short_log')
            sha.update(buf)
            offset += length
            read_count += 1
            if not checkpoint:
                require(offset <= n, 'no_matching_checkpoint_boundary')
                if offset == n:
                    require(sha.hexdigest() == meta['sha256'] and row['received'] == meta.get('last_byte'),
                            'checkpoint_mismatch')
                    checkpoint = True
            previous, last = tick, stamp
        require(checkpoint, 'no_verified_checkpoint')
        indexed = sha.hexdigest()
        while buf := raw.read(65536):
            sha.update(buf)
        require(raw.tell() == size, 'log_changed')
        return dict(classification='provisional_interrupted_prefix', hardware_acceptance='unverified', terminal=False,
                    checkpoint_bytes=n, checkpoint_matches=True, contiguous_timed_bytes=offset,
                    timed_after_checkpoint_without_reference_digest=offset-n,
                    unindexed_tail_bytes=size-offset, raw_bytes=size, read_count=read_count,
                    index_issue=reason, observed_indexed_sha256=indexed, observed_raw_sha256=sha.hexdigest(),
                    simulation_marker=os.path.lexists(p / 'SIMULATION.txt') or bool(meta.get('simulation')),
                    identity_verified=False)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path, help='stopped capture directory under work/')
    args = parser.parse_args()
    try:
        print(json.dumps(inspect(args.folder), indent=2))
    except Invalid as e:
        print('rejected:', e, file=sys.stderr)
        return 2
    except (ValueError, TypeError, KeyError, OSError, OverflowError, RecursionError):
        print('rejected: unavailable or malformed inputs', file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main())
