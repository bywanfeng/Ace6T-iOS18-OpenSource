#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Private synthetic inputs only. --local also checks a 12-hour virtual clock."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import runpy
import stat
import subprocess
import sys
import tempfile
from types import SimpleNamespace
from unittest.mock import patch
import tracemalloc

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT/'work/full74'))
import plrui
import xnuusb

if not __debug__:
    raise SystemExit('assertions required')
PREFIX = runpy.run_path(str(ROOT/'tools/check-plr-prefix.py'))
SESSION = runpy.run_path(str(ROOT/'tools/check-plr-session.py'))
TOKEN = 'abc00000000daaaa'
MARKER = 'R61 private synthetic files only. No boot receipt or handset.\n'
BANNER = b'PLR XNU USB CDC ACM v1\n'
GIB = 1024**3


def event(i):
    return (f'FXUI v2 us={i*6000} src=2 pid=4 n={i} type=400 mt=ab tid=1f lv=2 i=0 end=1 z=36 '.encode()
            + b'z'*54 + b'\n')


def prepare(scope, name, local=True):
    p = scope/name/TOKEN
    p.mkdir(parents=True, mode=0o700)
    (p/'SIMULATION.txt').write_text(MARKER)
    (p/'boot.json').write_text(json.dumps(dict(nonce=TOKEN, machine='PLR110', build='22G100', donor='D74AP',
        payload=dict(kernel_args=['plr-ui-lag=1'] if local else [], gpuaddon_checks={'local_ui':local}))))
    with (p/'synthetic.bin').open('xb') as out:
        out.write(BANNER)
        if local:
            for i in range(1, 9500):
                out.write(event(i))
        else:
            out.write(b'FXLOG 1.000 CommCenter[7] private synthetic test\n')
    return p


def collect(p, *, child=False, space=None, local=True):
    # Both discovery and TTY setup are replaced before collect() can run.
    source = p/'synthetic.bin'
    assert stat.S_ISREG(source.lstat().st_mode) and (p/'SIMULATION.txt').read_text() == MARKER
    notifications = []
    original = os.read
    count = 0

    def prepare_fd(fd):
        assert os.path.samestat(os.fstat(fd), source.lstat())

    def read(fd, n):
        nonlocal count
        prepare_fd(fd)
        count += 1
        if child and count == 13:
            os._exit(83)
        return original(fd, n)

    def notify(item):
        notifications.append(item)
        if local and item['state'] in ('waiting', 'attached', 'enumerated', 'receiving'):
            raise OSError('unexpected synchronous control path during local capture')

    if space is None:
        space = lambda path: SimpleNamespace(free=30*GIB)
    # Keep the first reported checkpoint deterministic, even under a paused
    # process on slow CI. Per-read monotonic_ns timestamps remain distinct.
    clock = (SimpleNamespace(monotonic=lambda: 123.5, monotonic_ns=xnuusb.time.monotonic_ns)
             if child else xnuusb.time)
    with patch.object(xnuusb, 'time', clock), \
            patch.object(xnuusb, 'serial_port', lambda: (True, {str(source)})), \
            patch.object(xnuusb, 'prepare', prepare_fd), patch.object(xnuusb.os, 'read', read), \
            patch.object(xnuusb.shutil, 'disk_usage', space):
        result = xnuusb.collect(p, wait=3, notify=notify)
    assert notifications[-1] == result == json.loads((p/'xnu-usb.json').read_bytes())
    if local:
        assert len(notifications) == 1
    else:
        assert {'waiting', 'enumerated', 'attached', 'receiving'} <= {r['state'] for r in notifications}
    return result


def verify_receipt(p, meta):
    # Exercise the normal receipt iterator in an isolated temporary directory.
    # No image or submission is generated. This cannot pass validate_primary().
    rows, info = SESSION['load_capture'](p, meta)
    assert rows.fingerprint and info['bytes'] == meta['bytes']
    assert info['sha256'] == hashlib.sha256((p/'xnu.log').read_bytes()).hexdigest()
    return info


def collision_and_profiles(scope):
    p = prepare(scope, 'local')
    (p/'live.log').write_bytes(b'pre-CDC trace\n')
    meta = collect(p)
    assert meta['state'] == 'disconnected' and meta['redacted_lines'] == 0
    assert (p/'xnu.log').read_bytes() == (p/'synthetic.bin').read_bytes()
    assert (p/'live.log').read_bytes().startswith(b'pre-CDC trace\n')
    assert verify_receipt(p, meta)['byte_limit'] == 32*GIB
    names = ('xnu.log', 'xnu-usb.json', 'xnu-rx.jsonl', 'live.log')
    def hashes():
        return [hashlib.sha256((p/n).read_bytes()).digest() for n in names]
    old = hashes()
    def reject(folder):
        with patch.object(xnuusb, 'serial_port', side_effect=AssertionError('unexpected discovery')):
            try:
                xnuusb.collect(folder)
            except FileExistsError:
                return
        raise AssertionError('reused directory')
    reject(p)
    assert old == hashes()
    for artifact in ('xnu.log', 'xnu-usb.json', 'xnu-rx.jsonl', 'xnu-usb.tmp'):
        other = prepare(scope, 'prior-'+artifact)
        (other/artifact).write_bytes(b'old')
        reject(other)
        assert (other/artifact).read_bytes() == b'old' and not (other/'live.log').exists()
    # Historical local read ceiling, still recognized by the original verifier.
    old_meta = dict(meta, byte_limit=512*1024**2)
    (p/'xnu-usb.json').write_text(json.dumps(old_meta))
    assert verify_receipt(p, old_meta)['byte_limit'] == 512*1024**2
    p = prepare(scope, 'legacy', local=False)
    old_meta = collect(p, local=False)
    assert verify_receipt(p, old_meta)['byte_limit'] == 64*1024**2
    assert b'private synthetic test' not in (p/'xnu.log').read_bytes()
    print('PASS 32 GiB and 512 MiB local receipts, 64 MiB legacy filtering and notifications, old artifacts protected')


def disk_and_control(scope):
    p = prepare(scope, 'stop')
    sequence = iter([2*GIB, 3*GIB])
    meta = collect(p, space=lambda _: SimpleNamespace(free=next(sequence)))
    assert meta['state'] == 'disk-limit' and meta['filesystem_free_bytes'] == 2*GIB
    assert verify_receipt(p, meta)['filesystem_free_bytes'] == 2*GIB
    p = prepare(scope, 'pressure')
    clock = SimpleNamespace(ns=10**9)
    clock.monotonic = lambda: clock.ns/10**9
    clock.monotonic_ns = lambda: clock.ns
    read = os.read
    def tick(fd, size):
        assert stat.S_ISREG(os.fstat(fd).st_mode)
        clock.ns += 10**9
        return read(fd, size)
    def fail(state):
        raise OSError('injected provisional write error')
    stats = dict(boot_id=p.name, bytes=0, banner=False, device_seen=True)
    with patch.object(xnuusb, 'time', clock), patch.object(plrui, 'time', clock), \
            patch.object(xnuusb.os, 'read', tick), (p/'synthetic.bin').open('rb') as source, \
            patch.object(xnuusb.shutil, 'disk_usage', lambda _: SimpleNamespace(free=2*GIB+100*1024**2)):
        state = xnuusb.receive(source.fileno(), p, stats, fail)
    assert state == 'disconnected' and stats['progress_failures'] > 0
    assert (p/'synthetic.bin').read_bytes() == (p/'xnu.log').read_bytes()
    h = stats['ui_health']
    assert {'disk_reserve_near', 'disk_before_capture_limit', 'progress_write_failure'} <= set(h['warnings'])
    assert h['estimated_disk_s'] < h['deadline_remaining_s'] < h['estimated_capacity_s']
    assert h['disk_files_bytes'] == sum((p/n).stat().st_size for n in ('xnu.log', 'live.log', 'xnu-rx.jsonl'))
    p = prepare(scope, 'health-error')
    with patch.object(plrui.LocalView, 'report', side_effect=ValueError('injected snapshot failure')):
        meta = collect(p)
    assert 'health_snapshot_failure' in meta['ui_health']['warnings']
    assert (p/'synthetic.bin').read_bytes() == (p/'xnu.log').read_bytes()
    verify_receipt(p, meta)
    print('PASS three-file disk pressure, stop evidence, callback failures and byte-exact raw receive')


def interruption(scope):
    p = prepare(scope, 'abrupt')
    env = dict(os.environ, PLR_PRIVATE_TEST_CHILD=str(p))
    result = subprocess.run([sys.executable, '-B', str(Path(__file__).resolve())], env=env, timeout=30)
    assert result.returncode == 83
    def check():
        return PREFIX['inspect'](p, scope=scope)
    def reject(reason):
        try:
            check()
        except PREFIX['Invalid'] as e:
            assert str(e) == reason
            return
        raise AssertionError('unexpected acceptance')
    def stamps():
        return [(f.stat().st_mtime_ns, f.stat().st_size) for f in sorted(p.iterdir())]
    before = stamps()
    obs = check()
    assert not obs['terminal'] and obs['simulation_marker'] and not obs['identity_verified']
    assert obs['checkpoint_bytes'] == 65536 and obs['contiguous_timed_bytes'] == 12*65536
    assert obs['timed_after_checkpoint_without_reference_digest'] == 11*65536
    assert before == stamps()
    raw, rx, meta = p/'xnu.log', p/'xnu-rx.jsonl', p/'xnu-usb.json'
    original, index = raw.read_bytes(), rx.read_bytes()
    status = json.loads(meta.read_bytes())
    meta.write_text(json.dumps(dict(status, state='collector-error', byte_limit=512*1024**2)))
    assert check()['checkpoint_matches']
    meta.write_text(json.dumps(status))
    with PREFIX['private_file'](p, 'xnu.log', 32*GIB) as (_, size):
        assert size == len(original)
    try:
        with PREFIX['private_file'](p, 'xnu.log', 32*GIB):
            raw.write_bytes(original+b'change')
    except PREFIX['Invalid'] as ex:
        assert str(ex) == 'file_changed'
    else:
        raise AssertionError('file mutation was accepted')
    raw.write_bytes(original+b'partial')
    assert check()['unindexed_tail_bytes'] == 7
    rx.write_bytes(index[:-8])
    assert check()['index_issue'] == 'partial_or_long_index_row'
    assert check()['unindexed_tail_bytes'] == 65536+7
    rx.write_bytes(index.replace(b'"offset":65536,', b'"offset":65535,'))
    assert check()['contiguous_timed_bytes'] == 65536 and check()['index_issue'] == 'invalid_index_row'
    rx.write_bytes(index)
    raw.write_bytes(b'Z'+original[1:])
    reject('checkpoint_mismatch')
    raw.write_bytes(original)
    meta.write_text(json.dumps(dict(json.loads(meta.read_bytes()),state='disconnected')))
    reject('no_interrupted_checkpoint')
    raw.unlink()
    raw.symlink_to(p/'synthetic.bin')
    reject('file_type_or_size')
    print('PASS forced process exit, verified prefix only, partial tail, index gap, corruption, closed state and symlink rejection')


def hours(scope):
    clock = SimpleNamespace(ns=0)
    clock.monotonic_ns = lambda: clock.ns
    with patch.object(plrui, 'time', clock):
        v = plrui.LocalView(scope, xnuusb.LOCAL_UI_LIMIT)
        v._write = lambda data: None
        stats = {}
        tracemalloc.start()
        for i in range(1, 43201):
            clock.ns = i*10**9
            us = i*10**6
            data = event(i)
            if not i%60:
                data += f'PLR uistream v1 us={us} callbacks={i} errors=0 missing=0 last_us={us}\n'.encode()
                for source in range(1, 44):
                    n = i if source == 2 else 0
                    data += (f'PLR uistat v2 us={us} src={source} input={n} miss=0 queued={n} '
                             f'attempts={n} sent={n} format_us=1 peak_us=1\n').encode()
            v.record(data)
            if i%3 == 0:
                v.report(stats, 43200-i)
                assert len(v.points) <= 61
        current, peak = tracemalloc.get_traced_memory()
        tracemalloc.stop()
        assert v.health.messages.count['messages'] == 43200
        assert len(json.dumps(stats)) < 100000 and current < 2*1024**2 and peak < 4*1024**2
        v.flush()
    print('PASS 12 virtual hours, 43200 events, 14400 reports, Python-traced peak bytes', peak)


def main():
    if 'PLR_PRIVATE_TEST_CHILD' in os.environ:
        p = Path(os.environ['PLR_PRIVATE_TEST_CHILD'])
        assert p.name == TOKEN and p.parent.name == 'abrupt'
        collect(p, child=True)
        raise AssertionError('synthetic exit not reached')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--local', action='store_true', help='include 12 synthetic hours, no handset or archives')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as d:
        scope = Path(d).resolve()
        with patch.dict(SESSION['local_file'].__wrapped__.__globals__, WORK=scope):
            collision_and_profiles(scope)
            disk_and_control(scope)
            interruption(scope)
            if args.local:
                hours(scope)


if __name__ == '__main__':
    main()
