#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline, synthetic /private/var pressure and arrival-order regression.

--local uses the pinned Nuwa source and Xcode. Never calls into a device or
reads an earlier session. Temporary test data are not submission receipts.
"""
import argparse
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import runpy
import subprocess
import tempfile

if not __debug__:
    raise SystemExit('assertions required')
HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
UI = runpy.run_path(str(ROOT/'tools/check-plr-ui.py'))
WIRE, SPACE = UI['wire'], UI['plrspace']
SESSION = UI['session']
START = b'PLR fswatch v1 us=1 active=1'
OPEN = b'FXLOG local stream open all=1 labels=42 flags=120 log=1 trace=1 objc=1 monitor=1'
EXIT = b'PLR exit request 84 SpringBoard wait-status=5'
EXEC = b'PLR exec 95 SpringBoard'
RAM = b'PLR ramwatch v1 n=1 us=59 ok=1 usedKiB=1048576 poolKiB=1048576 rd=8 wr=10 full=0 alloc=0 short=0'
CHECK = b'obj_checksum_verify:6815: disk3s1 failed: cksum 0x0'
ERR = b'tx_flush_thread:16: disk3 tx_flush(28) failed, 92, # 28'
FULL = b'fs_tx_enter_internal:64: disk3s1 ENOSPC: space pressure 92'
CONFIG = dict(payload=dict(gpuaddon_checks=dict(local_ui=True, data_space_v1=True)))
MARKERS = (b'PLR fswatch v1 ', b'PLR fsbegin v1 ', b'PLR fsstat v1 ')


def sample(n, us, free=200000, avail=180000):
    return (f'PLR fsbegin v1 n={n} us={us}'.encode(),
            (f'PLR fsstat v1 n={n} us={us} took_us=39 reason=0 error=0 size=4096 '
             f'blocks=524288 free={free} avail={avail}').encode())


def seen(h):
    return h.report()['device_observations']['data_space']


def synthetic():
    Health = UI['plrui'].Health
    h = Health()
    assert SPACE.check_profile(h.report(), CONFIG) == 'data_space_watch_missing'
    assert not SPACE.check_profile(h.report(), {})
    assert SPACE.check_profile(h.report(), dict(payload=dict(gpuaddon_checks=dict(
        local_ui=True, data_space_v1=1)))) == 'data_space_profile_mismatch'
    assert SPACE.check_profile({}, CONFIG) == 'data_space_decoder_missing'
    h.feed(OPEN)
    h.feed(START)
    assert not SPACE.check_profile(h.report(), CONFIG)
    assert SPACE.check_profile(h.report(), {}) == 'data_space_unexpected_version'
    begin, end = sample(1, 10)
    for bad in (end.replace(b' v1 ', b' v2 '), end+b' x=1', end[:-1]+b'-',
                end.replace(b'524288', b'524289'), end.replace(b'200000', b'100000'),
                end.replace(b'reason=0', b'reason=1'), end.replace(b'4096', b'4095'),
                end.replace(b'error=0', b'error=28'), end.replace(b'blocks=', b'free='),
                end.replace(b'us=10 ', b'us=18446744073709551615 '), end.replace(b'n=1 ', b'n=01 '),
                begin.replace(b'n=1 ', b'n=0 '), START+b'0'):
        assert SPACE.metric(bad) is None, bad
    h.feed(begin)
    h.latest_us = 10_000_010
    assert 'data_space_pending' in h.report()['warnings']
    h.latest_us = 0
    h.feed(end)
    h.feed(RAM)
    o = h.report()
    data = o['device_observations']
    assert data['ram']['backing']['cap_bytes'] == 2**30
    assert not data['ram']['backing']['unused_budget_bytes']
    assert data['data_space']['latest']['total_bytes'] == 2**31
    assert data['data_space']['latest']['free_bytes'] == 200000*4096
    assert data['data_space']['latest']['avail_bytes'] == 180000*4096
    assert 'ram_resident_high' in o['warnings'] and 'data_space_low' not in o['warnings']
    for row in sample(2, 60_000_049, 200000, 50000):
        h.feed(row)
    low = seen(h)['latest']
    assert 'data_space_low' in h.report()['warnings']
    assert low['delta_avail_bytes'] == -130000*4096 and not low['delta_used_pp']
    for row in sample(3, 120_000_088, 10000, 0):
        h.feed(row)
    assert 'data_space_critical' in h.report()['warnings']
    assert seen(h)['latest']['delta_used_pp'] == 36.2396
    h.latest_us = 220_000_127
    assert 'data_space_stale' in h.report()['warnings'] and 'ram_resident_high' not in h.report()['warnings']
    assert 'data_space_critical' not in h.report()['warnings']
    h.feed(OPEN)
    assert seen(h)['last_valid_in_epoch'] is None
    assert SPACE.check_profile(h.report(), CONFIG) == 'data_space_watch_missing'
    h.feed(START.replace(b'us=1', b'us=220000128'))
    for row in sample(1, 225_000_128):
        h.feed(row)
    assert 'delta_avail_bytes' not in seen(h)['latest']
    assert seen(h)['watchers'] == 2
    for row in (sample(1, 225_000_128)[1], *sample(3, 285_000_167), sample(3, 285_000_207)[0],
                sample(4, 345_000_206)[0], *sample(5, 405_000_245), sample(6, 465_000_284)[1]):
        h.feed(row)
    assert seen(h)['gaps'] == {'time_regression':1, 'missing_begin':1, 'sequence_regression':1,
                               'missing_end':1, 'unmatched_end':1}
    assert 'delta_avail_bytes' not in seen(h)['latest']
    h.feed(START.replace(b'us=1 active=1', b'us=475000000 active=0'))
    assert 'data_space_unavailable' in h.report()['warnings']
    h.feed(sample(1, 480000000)[0])
    assert not seen(h)['pending']
    d = UI['Diagnostics']()
    d.feed(START)
    for n in range(1, 1051):
        for row in sample(n, n*60000050):
            d.feed(row)
        d.feed(EXIT)
        d.feed(EXEC)
    report = d.summary()
    series = report['data_space_history']
    assert series['samples']['omitted'] == 26 and series['springboard']['omitted'] == 1972
    assert series['samples']['records'][0]['n'] == 1 and series['samples']['records'][-1]['n'] == 1050
    assert len(json.dumps(report['health'])) < 100000
    assert report == d.summary()
    print('PASS 1 GiB resident / 2 GiB APFS, independent pressure, stale/pending/failed, epochs, bounded 1050 samples')


def arrival(tmp, rows):
    # The temporary receipt index is a standalone parser fixture, not a boot.
    # Seven-byte reads exercise split outer records and quoted marker text.
    path = tmp/'synthetic'
    path.mkdir()
    (path/'SIMULATION.txt').write_text('Synthetic Data pressure only.')
    raw = b'\r\n'.join([SESSION['BANNER'], *rows]) + b'\r\n'
    guard = WIRE.Filter(local_ui=True)
    assert b''.join(guard.push(raw[k:k+7]) for k in range(0,len(raw),7)) + guard.finish() == raw
    assert not guard.masked
    view = UI['plrui'].LocalView(path, 32*1024**3)
    for k in range(0, len(raw), 7):
        view.record(raw[k:k+7])
    view.flush()
    live = view.health.report()
    stamp = datetime(2026,1,1,tzinfo=timezone.utc).isoformat()
    meta = dict(bytes=len(raw), redacted_lines=0, first_byte=stamp, last_byte=stamp,
                sha256=hashlib.sha256(raw).hexdigest(), max_gap_ns=1_000_000, after_gap_offset=7)
    (path/'xnu.log').write_bytes(raw)
    (path/'xnu-usb.json').write_text(json.dumps(meta))
    with (path/'xnu-rx.jsonl').open('w') as f:
        for n, off in enumerate(range(0, len(raw), 7), 1):
            f.write(json.dumps(dict(received=stamp, monotonic_ns=n*1_000_000, offset=off,
                                    size=min(7, len(raw)-off)))+'\n')
    d = UI['Diagnostics']()
    stream = SESSION['ReceiptRows'](path, meta, SESSION['LOCAL_CAP'], False, False)
    assert len(list(stream)) == len(rows)+1
    SESSION['summarize'](stream, True, consume_row=d.primary_row)
    result = d.summary()
    space = result['health']['device_observations']['data_space']
    assert live['device_observations']['data_space']['ordered_counts'] == space['ordered_counts']
    assert 'quoted' not in json.dumps(space)
    return result


def chronology(tmp):
    quote = b'FXLOG 4.000 Preferences[7] '
    rows = [OPEN, START, *sample(1,10), quote+EXIT, quote+FULL, quote+ERR, quote+CHECK,
            b'obj_read:4: disk2s1 error 28', CHECK, ERR, EXIT, EXEC,
            *sample(2, 60000049, 50000, 25000),
            b'obj_write_prepare:2: disk3s1 error setting mapping for write 92',
            b'fs_map_file_offset_ext:20: disk3s1 Illegal byte sequence(92)',
            b'obj_read:4: disk3s1 errno 92', EXIT, EXEC, EXIT,
            FULL, b'fs_map_file_offset_ext:21: disk3s1 No space left on device(28)',
            EXEC, EXIT, EXEC, EXIT]
    r = arrival(tmp, rows)
    s = r['health']['device_observations']['data_space']
    assert s['ordered_counts'] == dict(sample=2, low_space=1, checksum=1, errno92=4,
                                        enospc=2, sb_exit=5, sb_exec=4)
    assert s['exit_requests_around_first'] == dict(checksum=dict(before=0, after=5),
        errno92=dict(before=0, after=5), low_space=dict(before=1, after=4), enospc=dict(before=3, after=2))
    first = s['first']
    assert first['errno92']['rx_us'] < first['sb_exit']['rx_us'] < first['enospc']['rx_us']
    assert first['enospc']['line'] == rows.index(FULL)+2
    assert first['sb_exec']['after_exit_rx_us'] == first['sb_exec']['rx_us']-first['sb_exit']['rx_us']
    assert all('us' not in row for row in r['data_space_history']['springboard']['records'])
    print('PASS split reads, arrival order, EILSEQ vs ENOSPC vs SB exit/exec, outer records only')


def compiled(tmp, tsan):
    builder = runpy.run_path(str(ROOT/'port-full74/device/scripts/build-plr-userspace.py'))
    sdk = builder['read'](['xcrun','--sdk','iphoneos','--show-sdk-path'])
    for local in (False, True):
        source = builder['make_logdump_source'](local)
        out = tmp/('fuxi-local' if local else 'fuxi-legacy')
        cmd = ['xcrun','clang','-target',builder['TRIPLE'],'-isysroot',sdk,
               '-O2','-g0','-fobjc-arc','-fstack-protector-strong','-framework','Foundation',
               '-I',builder['PKG'],'-x','objective-c','-','-o',out]
        if local:
            cmd.extend(['-Wall','-Werror'])
            (tmp/'generated.m').write_text(source)
        subprocess.run(cmd, input=source, text=True, check=True)
        builder['check_arm64e'](out)
        b = out.read_bytes()
        names = subprocess.check_output(['xcrun','nm','-uj',out], text=True).splitlines()
        assert all((mark in b)==local for mark in MARKERS)
        assert ('_statfs' in names)==local
        if local:
            assert b'/private/var\0' in b and '_dispatch_after' in names
            assert b'privacy=protected' not in b and b'FXUI v2 us=' in b
        print('PASS iOS arm64e link', out.name, len(b), 'B', hashlib.sha256(b).hexdigest())
    for sanitizer in (['address,undefined', 'thread'] if tsan else ['address,undefined']):
        exe = tmp/'host'
        subprocess.run(['xcrun','clang','-O1','-Wall','-Werror','-fobjc-arc','-framework','Foundation',
                        '-I',builder['PKG'],'-I',tmp,'-fsanitize='+sanitizer,'-fno-sanitize-recover=all',
                        HERE/'test-space.m','-o',exe], check=True)
        lines = subprocess.check_output([exe], timeout=15).splitlines()
        assert sum(line.startswith(MARKERS) for line in lines)==49
        assert all(SPACE.metric(line) for line in lines if line.startswith(MARKERS))
        begin, completion = (next(i for i,line in enumerate(lines) if line.startswith(mark)) for mark in MARKERS[1:])
        assert all(any(line.startswith(mark) for line in lines[begin+1:completion])
                   for mark in (b'PLR uistream v1 ', b'FXUI v2 '))
        folder = tmp/sanitizer
        folder.mkdir()
        r = arrival(folder, lines)
        s = r['health']['device_observations']['data_space']
        assert s['outcomes'] == dict(ok=8, syscall=1, wrong_mount=3, mount_flags=5, geometry=6, clock_regressed=1)
        assert not s['gaps'] and s['max_statfs_us']==120000039
        assert s['ordered_counts'] == dict(sample=24, low_space=2)
        assert s['minimum_available_sample']['avail_bytes']==0
        samples = r['data_space_history']['samples']['records']
        assert samples[3]['error']==5 and all('avail_bytes' not in x for x in samples[3:19])
        assert all('delta_avail_bytes' not in samples[i] for i in (19, 20))
        assert samples[21]['delta_avail_bytes']==0
        print('PASS', sanitizer, 'generated stream, serial utility job, blocked statfs, concurrent FXUI/heartbeat, 24 outcomes')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--local', action='store_true', help='require pinned Nuwa, macOS and iPhoneOS SDKs')
    cli.add_argument('--tsan', action='store_true', help='also use ThreadSanitizer with --local')
    args = cli.parse_args()
    if args.tsan and not args.local:
        cli.error('--tsan requires --local')
    synthetic()
    with tempfile.TemporaryDirectory(prefix='space-r61-', dir=ROOT/'work') as d:
        base = Path(d).resolve()
        chronology(base)
        if args.local:
            compiled(base, args.tsan)
