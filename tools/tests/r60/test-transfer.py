#!/usr/bin/env python3
"""Preflight only. Rehearse the file server against an in-memory peer.

Use a private, prepared host and an unsubmitted ID. No device context, no
boot-directory writes, no persistent receipt, no physical delivery claim.
"""
import argparse
import contextlib
import hashlib
import io
from pathlib import Path
import re
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]


def check(boot):
    if not __debug__ or not re.fullmatch('[a-f0-9]{16}', boot):
        raise SystemExit('Use Python with assertions and an exact BOOT_ID')
    sys.path.insert(0, str(ROOT / 'work/full74'))
    import selected
    selected.NONCE = boot
    selected.OUT = selected.BASE / 'out' / boot
    selected.IMAGE = selected.OUT / 'boot.img'
    selected.INFO = selected.read(selected.OUT / 'boot.json')
    selected.SHA = selected.INFO['image_sha256']
    selected.qualify()
    import serve
    rows = serve.plan()
    count = total = done = 0
    expected = 0
    digest = None

    def requests():
        nonlocal expected, digest, done
        for i, row in enumerate(rows):
            n = row['n']
            digest = hashlib.sha256()
            for offset in range(0, n, serve.LIMIT):
                expected = min(n - offset, serve.LIMIT)
                yield serve.HEAD.pack(b'PLR18USB', i, expected, offset, n,
                                      bytes.fromhex(row['sha256']))
                assert expected == 0
            assert digest.hexdigest() == row['sha256'], i
            done += 1
        assert (done, count, total) == (38, 8262, 8659980407)
        yield serve.HEAD.pack(b'PLR18END', done, count, total, 0, bytes(32))

    def consume(chunk):
        nonlocal expected, count, total
        assert len(chunk) == expected > 0
        digest.update(chunk)
        total += expected
        count += 1
        expected = 0
        return len(chunk)

    with tempfile.TemporaryDirectory(prefix='offline-media-') as tmp:
        serve.ROUND = Path(tmp)
        peer = requests()
        with contextlib.redirect_stdout(io.StringIO()):
            result = serve.serve(peer.__next__, consume, rows)
        assert next(peer, None) is None
        assert (result['bytes'], result['blocks'], result['segments']) == (total, count, done)
    print(f'PASS {boot} offline RAM peer, {done} file digests, {count} chunks, {total} B. No USB test.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--boot', required=True)
    check(parser.parse_args().boot)
