#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Run synthetic in-memory CDC reads. No serial discovery, USB, or device APIs."""
import errno
import hashlib
import json
import os
from pathlib import Path
import runpy
import sys
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT/'work/full74'))
import bootresult
import plrlogprivacy
import xnuusb

if not __debug__:
    raise RuntimeError('privacy regression needs assertions')
SCRATCH = ROOT/'work/r58-scratch/privacy'
SCRATCH.mkdir(parents=True, exist_ok=True)
SAFE = b'ACE6T_GPU submit #1 proc=backboardd method=3 cost=207\r\n'
MPSS = b'PLR MPSS v1 sample=9 result=15 items=31 state=143 restart=1\n'
PRIVATE = b'FXLOG    3.200 CommCenter[42] error canary\n'
CATEGORY = b'FXLOG    3.300 CommCenter[42] privacy=protected event=timeout\n'
BANNER = b'PLR XNU USB CDC ACM v1\r\n'
WATCH = b'watchdog poll for service CommCenter returned successfully\n'


def stream(parts):
    f = plrlogprivacy.Filter()
    chunks = []
    for part in parts:
        chunks.append(f.push(part))
        assert len(f.pending) <= plrlogprivacy.MAX_LINE
        assert b'canary' not in chunks[-1].lower()
    result = b''.join(chunks) + f.finish()
    assert len(result) == sum(map(len, parts))
    assert not f.finish() and b'canary' not in result.lower()
    return result


def exercise(parts, end=b'', limit=64*1024*1024, timing=True):
    """Reproduce collect() with a fake descriptor and synthetic bytes only."""
    original = b''.join(parts)[:limit]
    pending = list(parts)
    offsets = []
    notifications = []
    with tempfile.TemporaryDirectory(dir=SCRATCH) as tmp:
        directory = Path(tmp)
        if not timing:
            (directory/'xnu-rx.jsonl').mkdir()

        class Synthetic:
            O_RDWR, O_NOCTTY, O_NONBLOCK, O_EXCL, O_CREAT, O_WRONLY, O_NOFOLLOW = (
                os.O_RDWR, os.O_NOCTTY, os.O_NONBLOCK, os.O_EXCL, os.O_CREAT, os.O_WRONLY, os.O_NOFOLLOW)
            environ = {}
            fdopen = staticmethod(os.fdopen)

            @staticmethod
            def open(path, mode, *args):
                if path == 'synthetic': return -27
                assert path == directory/'xnu.log'
                return os.open(path, mode, *args)

            @staticmethod
            def close(fd):
                assert fd == -27

            @staticmethod
            def read(fd, size):
                assert fd == -27
                if not pending:
                    if isinstance(end, BaseException): raise end
                    return b''
                chunk = pending.pop(0)
                if len(chunk) > size:
                    pending.insert(0, chunk[size:])
                    chunk = chunk[:size]
                offsets.append(len(chunk))
                return chunk

        def notify(meta):
            notifications.append(meta)
            stored = (directory/'xnu.log').read_bytes() if (directory/'xnu.log').exists() else b''
            assert b'canary' not in stored.lower() and b'canary' not in json.dumps(meta).encode()
            assert len(stored) == meta['bytes']
            if 'sha256' in meta:
                assert hashlib.sha256(stored).hexdigest() == meta['sha256']

        with patch.object(xnuusb, 'os', Synthetic), patch.object(xnuusb, 'CAPTURE_LIMIT', limit), \
             patch.object(xnuusb, 'serial_port', return_value=(True, {'synthetic'})), \
             patch.object(xnuusb, 'prepare', side_effect=lambda fd: None), \
             patch.object(xnuusb.select, 'select', return_value=([-27], [], [])):
            meta = xnuusb.collect(directory, wait=1, notify=notify)
        assert notifications and notifications[-1] == meta
        assert json.loads((directory/'xnu-usb.json').read_bytes()) == meta
        store = (directory/'xnu.log').read_bytes()
        assert len(store) == len(original) == meta['bytes']
        assert hashlib.sha256(store).hexdigest() == meta['sha256']
        assert store == stream([original])
        assert (directory/'xnu.log').stat().st_mode & 0o777 == 0o600
        if timing:
            rows = [json.loads(r) for r in (directory/'xnu-rx.jsonl').read_text().splitlines()]
            assert offsets == [r['size'] for r in rows]
            offset = 0
            for row in rows:
                assert row['offset'] == offset and row['monotonic_ns'] > 0
                offset += row['size']
            assert offset == len(store)
        else:
            assert meta['timing_error'] in ('FileExistsError', 'IsADirectoryError')
        secondary = bootresult.inspect_xnu(directory/'xnu.log')
        assert b'canary' not in json.dumps(secondary).encode()
        for file in directory.iterdir():
            assert file.name in {'xnu.log', 'live.log', 'xnu-usb.json', 'xnu-rx.jsonl'}
            if file.is_file():
                assert b'canary' not in file.read_bytes().lower()
        return store, (directory/'live.log').read_bytes(), meta


def main():
    build = runpy.run_path(str(ROOT/'port-full74/device/scripts/build-plr-userspace.py'))
    source = build['make_logdump_source']()
    assert 'at, name, entry->pid, text' not in source
    assert 'at, source, entry->pid, body' in source and 'plrLogBody(source, text)' in source
    assert 'cellularLines < 4u' in source and 'windowLines < 60u' in source
    for p in ('CommCenter','MobilePhone','callservicesd','WirelessRadioManagerd'):
        assert p in build['LOG_PROCESSES']
    useful = [BANNER, SAFE, MPSS, CATEGORY, WATCH, b'PLR exec 23 CommCenter\n',
              b'PLR scan F12 us=190000000 active=2 intf1=0 intf2=0\n',
              b'PLR copy F24 prep_us=1300 copy_us=12489 total_us=13789 a829=1\n',
              b'FXLOG 12345.678 backboardd[8] native-metal: error method=1\n',
              b'FXLOG   1.000 Camera[111] plr-camera-hal unavailable\n']
    wd = b'watchdogd: service-monitoring thread: 500000000001: '
    useful.extend([wd + b'INFO: watchdog poll for service CommCenter returned successfully, 3 successful checkins\r\n',
                   wd + b'ERROR: bootstrap_look_up service: com.apple.wifid.watchdog failed with error: Unknown service name\n',
                   b'PLR BB fault n=1 pid=7 pc=201234567 cacheSlide=0 esr=96000000 code=2 map=1 prot=3 attr=44 off=0 size=20000 span=8000 room=20000 pair=1 mod16=0\n',
                   b'PLR surface bounds ok=0 n=3 w=1080 h=2400 stride=4320 alloc=10368000 length=10368000 format=42475241 planes=0\n'])
    for line in useful[-4:]:
        bad = line.rstrip() + b' canary\n'
        assert b'canary' not in stream([bad])
    err = wd + b'ERROR: checkin with service: CommCenter canary\n'
    assert b'CommCenter' in stream([err]) and b'canary' not in stream([err])
    assert stream(useful) == b''.join(useful)
    hidden = [PRIVATE, b'canary continuation\n', b'FXLOG 2.300 MobilePhone[1] canary\r\n',
              b'FXLOG 2.300 callservicesd[2] canary\n', b'FXLOG 2.300 WirelessRadioManagerd[3] canary\n',
              CATEGORY[:-1] + b' canary\n', b'PLR exec 23 CommCenter canary\n',
              b'FXLOG 2.400 SpringBoard[5] I-M-E-I=canary\n', b'PLR IMSI=canary\n', b'PLR E.I.D=canary\n',
              b'PLR msisdn canary\n', b'PLR qMi dump=canary\n', b'PLR \xffcanary\n', b'PLR abc\x00canary\n',
              b'PLR iccid=canary\rPLR canary\n', b'PLR 000-000-0000 canary\n', b'PLR tel:canary\n',
              b'PLR *#06# canary\n', b'PLR fake@canary.invalid\n', b'PLR 00:00:00:00:00:00 canary\n',
              'PLR 来电 canary\n'.encode(), 'PLR ＩＭＥＩ canary\n'.encode()]
    for key, value in [(b'sample=9',b'sample=10'),(b'items=31',b'items=32'),
                       (b'result=15',b'result=16'),(b'state=143',b'state=144'),(b'restart=1',b'restart=2')]:
        assert b'PLR MPSS' not in stream([MPSS.replace(key,value)])
    assert b'PLR MPSS' not in stream([MPSS[:-1] + b' canary\n'])
    raw = BANNER + b''.join(hidden) + SAFE + MPSS + CATEGORY + b'PLR FIRST panic(cpu 1 caller canary'
    wanted = stream([raw])
    for i in range(len(raw)+1):
        assert stream([raw[:i],raw[i:]]) == wanted
    assert stream([bytes([v]) for v in raw]) == wanted
    assert wanted.endswith(b' ') and b'PLR FIRST panic(cpu' in wanted
    giant = b'PLR '+ b'a' * 65536 + b'canary\ncanary\n'
    assert stream([giant, SAFE]).endswith(SAFE)
    for size in (4094, 4095, 4096, 4097, 8192):
        big = b'PLR ' + b'z' * (size-4) + b'\r\n'
        for pos in (0, 1, 4095, 4096, size-1, size, size+1):
            assert stream([big[:pos], big[pos:], SAFE]) == stream([big, SAFE])
    assert stream([b'PLR canary']).startswith(b'[redacted]')
    data, live, meta = exercise([bytes([v]) for v in raw])
    assert meta['state'] == 'disconnected' and meta['banner']
    assert meta['panic_offset'] == raw.index(b'PLR FIRST panic(cpu')
    assert SAFE.strip() in live and CATEGORY.strip() in live and MPSS.strip() in live
    assert data == wanted
    for e in (errno.EIO, errno.EINVAL):
        _, _, meta = exercise([BANNER, giant, SAFE, b'FXLOG 1.100 MobilePhone[1] canary'],
                              OSError(e, 'canary'), timing=False)
        assert meta['state'] == ('disconnected' if e == errno.EIO else 'collector-error')
    _, _, meta = exercise([SAFE, PRIVATE], limit=len(SAFE)+len(PRIVATE)-1)
    assert meta['state'] == 'size-limit'
    print('PASS privacy, FXLOG, MPSS bounds, all CDC splits, EOF, malformed, overflow, '
          'short capture, collector errors, storage SHA-256 and timing')


if __name__ == '__main__':
    main()
