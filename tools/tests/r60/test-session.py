#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Synthetic parser checks. --local additionally verifies the separate R56+/R59 archives."""
import contextlib
from datetime import datetime, timedelta, timezone
import hashlib
import io
import json
import os
from pathlib import Path
import runpy
import sys
import tempfile
import tracemalloc

ROOT = Path(__file__).resolve().parents[3]
API = runpy.run_path(str(ROOT / 'tools/check-plr-session.py'))
SCRATCH = ROOT / 'work/r60-scratch/session'
BASE = datetime(2026, 1, 1, tzinfo=timezone.utc)
TOKEN = 'abcd1234abcd1234'
SECRET = 'UNPRINTABLE_TEST_MARKER'
if not __debug__ or sys.argv[1:] not in ([], ['--local']):
    raise SystemExit('run without -O, optional --local')


def rejects(fn, *args, **kwargs):
    try:
        API[fn](*args, **kwargs)
    except API['Invalid']:
        return
    raise AssertionError('unsafe input accepted by ' + fn)


def row(n, text, at):
    return n, text.encode(), round(at * 1e9), BASE + timedelta(seconds=at)


def synthetic():
    main = [row(1, 'FXLOG 1.000 ' + SECRET, 1), row(2, 'FXLOG 10.000 end', 10)]
    tail = [row(1, 'FXLOG 11.000 replay', 810),
            row(2, 'ACE6T_GPU submit #4096 proc=backboardd', 810),
            row(3, 'watchdogd watchdog poll for service backboardd returned successfully 7 successful checkins', 810),
            row(4, 'FXLOG 35.000 torn fs_tx_enter_internal:1 error 92', 810),
            row(5, 'obj_checksum_verify:1 failed', 810),
            row(6, 'FXLOG 810.500 now', 810.5),
            row(7, 'watchdogd watchdog poll for service backboardd returned successfully 85 successful checkins', 811),
            row(8, 'watchdogd ERROR: checkin with service: SpringBoard', 811),
            row(9, 'PLR exit request 12 SpringBoard wait-status=85', 812),
            row(10, 'PLR exit request 13 SpringBoard wait-status=5', 817),
            row(11, 'FXLOG 822.000 new', 822)]
    parts = API['split_replay'](main, tail)
    assert parts['classification'] == 'replay_then_clock_aligned_rx'
    assert parts['gap']['uncertain_lines'] == [4, 5] and parts['gap']['fxlog_delta_s'] == 775.5
    assert parts['post_gap']['springboard_sigtrap']['rx_interval_s']['median'] == 5
    assert parts['post_gap']['ui']['SpringBoard']['watchdog_errors'] == 1
    assert parts['post_gap']['apfs']['lines'] is None and parts['replay']['gpu']['last_submit'] == 4096
    total = API['summarize'](tail, False)
    assert total['ui']['backboardd']['watchdog_success']['unobserved_numbers'] == 77
    assert total['apfs']['diagnostic_lines_by_function'] == {'obj_checksum_verify': 1}
    data=API['summarize']([row(i, text,810) for i,text in enumerate((
        'tx_flush_thread:1: disk3 tx_flush(92) failed, 28, # 92',
        'obj_write_prepare:8: disk3s1 error setting mapping for write 92',
        'prepare_write_and_lock:2: disk3s1 Illegal byte sequence(92)',
        'obj_write_prepare:8: disk3s1 error deleting old mapping 92',
        'tx_flush_thread:1: disk3 tx_flush(2675) failed, 92, # 3827',
        'fs_tx_enter_internal:42: disk3s1 error 92',
        'fs_tx_enter_internal:42: disk3s1 error 920',
        'fs_tx_enter_internal:42: disk3s1 ENOSPC:',
        'fs_map_file_offset_ext:13: disk3s1 No space left on device(28)',
        'FXUI v2 quoted fs_tx_enter_internal:42: disk3s1 error 92',
        'FXLOG 1.000 quoted fs_tx_enter_internal:42: disk3s1 error 92'),1)],False)['apfs']
    assert data['explicit_errno92']==5 and data['explicit_enospc']==3
    assert data['first_last_diagnostic_line']=={'errno92':[2,6],'enospc':[1,9]}
    assert 'rx_interval_s' not in total['springboard_sigtrap']
    for rows in ([], tail[:5], tail[:-1], tail + [row(12, 'FXLOG 1.000 restarted', 823)],
                 tail + [row(12, 'FXLOG 1234.000 jump', 823)],
                 [row(1, 'FXLOG 10.000 old', 10), row(2, 'FXLOG 810.000 now', 810)]):
        assert API['split_replay'](main, rows)['classification'] == 'unresolved'
    copies = [row(i, f'PLR copy F{f} src=0 dst=4 prep_us=1 copy_us=2 total_us={i} a829=1', i)
              for i, f in enumerate((1, 16, 64, 128, 512), 1)]
    assert API['summarize'](copies, True)['gpu']['f1_16_64_512']['total_us']['median'] == 2.5
    for rows in (copies[:-1], copies + copies[:1]):
        assert API['summarize'](rows, True)['gpu']['f1_16_64_512'] is None
    assert SECRET not in json.dumps(API['summarize'](main, True))
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        assert API['main'](['--' + SECRET]) == 2
    assert SECRET not in out.getvalue()
    rejects('audit', TOKEN, legacy=True)
    rejects('audit', API['LEGACY'], 'arbitrary', True)
    rejects('audit', '../' + TOKEN)


def artifacts(tmp):
    raw = API['BANNER'] + b'\nPLR exit request 1 backboardd wait-status=a\n' + SECRET.encode()
    first, last = BASE.isoformat(), (BASE + timedelta(seconds=1)).isoformat()
    meta = dict(boot_id=TOKEN, bytes=len(raw), started=first, first_byte=first, last_byte=last, updated=last,
                attached=first, state='time-limit', privacy='plr-v1', redacted_lines=0, device_seen=True,
                banner=True, sha256=hashlib.sha256(raw).hexdigest(), max_gap_ns=10**9, after_gap_offset=8)
    rx = [dict(offset=0, size=8, received=first, monotonic_ns=1),
          dict(offset=8, size=len(raw)-8, received=last, monotonic_ns=10**9+1)]
    (tmp/'xnu.log').write_bytes(raw)
    (tmp/'xnu-usb.json').write_text(json.dumps(meta))

    def index(entries):
        (tmp/'xnu-rx.jsonl').write_text(''.join(json.dumps(e)+'\n' for e in entries))

    index(rx)
    rows, info = API['load_capture'](tmp, meta)
    assert info['incomplete_tail_bytes'] == len(SECRET)
    assert API['summarize'](rows, True)['backboardd_sigbus']['n'] == 1
    for key, value in (('sha256', '0'*64), ('privacy', 'x'), ('bytes', 1), ('banner', False),
                       ('first_byte', last), ('simulation', True), ('after_gap_offset', 1)):
        rejects('load_capture', tmp, {**meta, key: value})
    for key, value in (('offset', 7), ('size', 1), ('monotonic_ns', 1), ('received', first)):
        index([rx[0], {**rx[1], key: value}])
        rejects('load_capture', tmp, meta)
    follow = dict(continuation=True, contiguous=False, read_only=True, prior_boot=TOKEN, prior_last_byte=last,
                  started=(BASE + timedelta(seconds=10)).isoformat(), prior_log_sha256=meta['sha256'])
    API['validate_follow'](TOKEN, meta, follow)
    for key, value in (('contiguous', True), ('continuation', False), ('read_only', False),
                       ('prior_boot', 'bad'), ('prior_log_sha256', '0'*64), ('prior_last_byte', first),
                       ('boot_id', 'another'), ('started', first)):
        rejects('validate_follow', TOKEN, meta, {**follow, key: value})
    kernel, image = 'a'*64, 'b'*64
    boot = dict(machine='PLR110', donor='D74AP', build='22G100', nonce=TOKEN, kernel=kernel, image_sha256=image)
    sub = dict(requested_nonce=TOKEN, kernel=kernel, image=image)
    result = dict(boot_id=TOKEN, simulation=True, image=image)
    for name, record in [('boot.json', boot), ('submitted.json', sub), ('boot-result.json', result)]:
        (tmp/name).write_text(json.dumps(record))
    rejects('validate_primary', tmp, TOKEN, meta)
    rejects('validate_primary', tmp, '0'*16, meta)
    (tmp/'alias').symlink_to('xnu.log')
    os.mkfifo(tmp/'pipe')
    for name in ('alias', 'pipe', '../xnu.log'):
        rejects('read_local', tmp, name, 100)


def local_ui(tmp):
    folder = tmp / TOKEN
    folder.mkdir()
    image = b'synthetic-image-for-parser-tests-only'
    digest = hashlib.sha256(image).hexdigest()
    kernel = '3' * 64
    boot = dict(machine='PLR110', donor='D74AP', build='22G100', nonce=TOKEN, kernel=kernel,
                image_sha256=digest, image_bytes=len(image),
                payload=dict(kernel_args=['plr-ui-lag=1'], gpuaddon_checks=dict(local_ui=True)))
    frame = ('FXUI v1 us=1 src=1 pid=1 n=1 k=1 i=0 end=1 cut=0 ' + SECRET +
             ' no space left on device critical lines throttled PLR XNU USB CDC ACM v1\n').encode()
    swipe = b'PLR swipe v1 n=1 f=1 hid=1 phase=1 hid_us=1 valid_us=2 start_us=3 post_us=4 retire_us=5 mode=0\n'
    quoted = b'FXLOG 2.000 app[1] setGPURole nil IOGPU no space left on device critical lines throttled\n'
    raw = API['BANNER']+b'\r\n'+frame+quoted+b'A'*8192+b'\n'+swipe+b'TAIL'
    first, last = BASE.isoformat(), (BASE+timedelta(seconds=1)).isoformat()
    meta = dict(boot_id=TOKEN, bytes=len(raw), started=first, first_byte=first, last_byte=last, updated=last,
                attached=first, state='time-limit', privacy=API['LOCAL_PROFILE'], byte_limit=API['LOCAL_CAP'],
                redacted_lines=0, device_seen=True, banner=True, sha256=hashlib.sha256(raw).hexdigest(),
                max_gap_ns=100, after_gap_offset=3)
    spans = [0, 3, 120, 4080, len(raw)-37, len(raw)]
    rx = [dict(offset=a, size=b-a, received=first if a==0 else last, monotonic_ns=i*100+1)
          for i,(a,b) in enumerate(zip(spans,spans[1:]))]
    def store(name, obj):
        (folder/name).write_text(json.dumps(obj))
    def index(rows):
        (folder/'xnu-rx.jsonl').write_text(''.join(json.dumps(r)+'\n' for r in rows))
    (folder/'xnu.log').write_bytes(raw)
    (folder/'boot.img').write_bytes(image)
    store('boot.json',boot)
    store('submitted.json',dict(requested_nonce=TOKEN, kernel=kernel, image=digest,
                                partition_writes_requested=False, mode='boot-and-serve',
                                phase='fastboot-boot', when=first))
    store('boot-result.json',dict(boot_id=TOKEN,image=digest,simulation=False,phase='xnu-cdc',
                                  outcome='capture-ended',capture=meta,xnu=dict(bytes=len(raw)),updated=last))
    store('xnu-usb.json',meta)
    index(rx)
    API['validate_primary'](folder,TOKEN,meta)
    rows, info = API['load_capture'](folder,meta)
    assert info['local_ui_only'] is True and info['integrity']=='sha256_plr_local_ui_v1'
    assert info['byte_limit']==32*1024**3 and API['LOCAL_CAP_V1']==512*1024**2
    for cap in (API['CAP'],API['LOCAL_CAP_V1'],API['LOCAL_CAP']):
        API['capture_size'](dict(bytes=cap,state='size-limit'),cap)
        API['capture_size'](dict(bytes=cap-1,state='time-limit'),cap)
        for size in (cap-1,cap+1,0,-1,True,float(cap)):
            rejects('capture_size',dict(bytes=size,state='size-limit'),cap)
    rejects('capture_limit',folder,{**meta,'redacted_lines':1},False,False)
    for limit in (2**32, API['LOCAL_CAP_V1']-1, API['LOCAL_CAP']-1, API['LOCAL_CAP']+1):
        rejects('capture_limit',folder,{**meta,'byte_limit':limit},False,False)
    assert (folder/'xnu.log').read_bytes()==raw
    assert info['oversized_lines']==1 and info['incomplete_tail_bytes']==4
    found=[]
    summary=API['summarize'](rows,True,consume=lambda v: found.append(v) if v.startswith(b'PLR swipe ') else None)
    assert found==[swipe.rstrip()] and summary['lines']==[1,5]
    assert summary['gpu']['nil_iogpu_role_lines']==0 and summary['fxlog_s']==[2.,2.]
    assert summary['fxlog_throttle_reports']==summary['no_space_message_lines']==0
    assert SECRET not in json.dumps([summary,info])
    for override in [dict(byte_limit=API['CAP']),dict(privacy='plr-v1'),
                     dict(boot_id='0'*16),dict(bytes=API['LOCAL_CAP']+1),dict(state='size-limit')]:
        rejects('load_capture',folder,{**meta,**override})
    rejects('load_capture',folder,{**meta,'banner':False},follow=True)
    for key, value in [('kernel_args',[]),('kernel_args','plr-ui-lag=1'),('kernel_args',['plr-ui-lag=1x']),
                       ('kernel_args',['plr-ui-lag=1','plr-ui-lag=0']),('gpuaddon_checks',dict(local_ui=1)),
                       ('gpuaddon_checks',dict(local_ui=False))]:
        store('boot.json',{**boot,'payload':{**boot['payload'],key:value}})
        rejects('load_capture',folder,meta)
    store('boot.json',boot)
    # Disk reserve is an explicit terminal reason only for the 32 GiB
    # profile. Keep the otherwise valid metadata identical on disk.
    reserve=API['LOCAL_FREE_RESERVE']
    assert reserve==2*1024**3
    disk={**meta,'state':'disk-limit'}
    for free in [reserve,0]:
        record={**disk,'filesystem_free_bytes':free}
        store('xnu-usb.json',record)
        _, details=API['load_capture'](folder,record)
        assert details['state']=='disk-limit' and details['filesystem_free_bytes']==free
        assert details['reserve_bytes']==reserve
    for change in [{},*({'filesystem_free_bytes':v} for v in (-1,True,None,reserve+1,float(reserve))),
                   dict(filesystem_free_bytes=0,byte_limit=API['LOCAL_CAP_V1']),
                   dict(filesystem_free_bytes=0,privacy='plr-v1',byte_limit=API['CAP'])]:
        record={**disk,**change}
        store('xnu-usb.json',record)
        rejects('load_capture',folder,record)
    # One byte and seven byte callbacks produce an index larger than the log.
    for width in (1,7):
        fragmented=[dict(offset=i,size=min(width,len(raw)-i),received=last if i else first,monotonic_ns=i+1)
                    for i in range(0,len(raw),width)]
        record={**meta,'max_gap_ns':width,'after_gap_offset':width}
        store('xnu-usb.json',record)
        index(fragmented)
        assert (folder/'xnu-rx.jsonl').stat().st_size>10*len(raw)
        narrow,_=API['load_capture'](folder,record)
        assert API['summarize'](narrow,True)==summary
        index([*fragmented[:-1],{**fragmented[-1],'offset':0}])
        rejects('load_capture',folder,record)
    store('xnu-usb.json',meta)
    index([{**rx[0],'extra':1},*rx[1:]])
    rejects('load_capture',folder,meta)
    index([{**r,'monotonic_ns':r['monotonic_ns']+1} for r in rx])
    rejects('summarize',rows,True)
    (folder/'xnu-rx.jsonl').write_bytes(b'x'*513+b'\n')
    rejects('load_capture',folder,meta)
    index(rx)
    # Distinct profile limits. No need to allocate or read a 512 MiB sample.
    with (folder/'xnu.log').open('r+b') as rawfile:
        rawfile.truncate(API['CAP']+1)
    rejects('load_capture',folder,{**meta,'privacy':'plr-v1','bytes':API['CAP']+1,'byte_limit':API['CAP']})


def stress(tmp):
    """Full profile ceiling via sparse bytes. Never allocate a 512 MiB Python object."""
    folder = tmp/TOKEN
    size, chunk = API['LOCAL_CAP_V1'], 65536
    start = API['BANNER']+b'\n'
    end = b'\nPLR exit request 1 SpringBoard wait-status=5\n'
    with (folder/'xnu.log').open('wb') as stream:
        stream.write(start)
        stream.seek(size-len(end))
        stream.write(end)
    stamp = BASE.isoformat()
    sha = hashlib.sha256()
    with (folder/'xnu-rx.jsonl').open('w') as idx:
        for pos in range(0,size,chunk):
            block = bytearray(chunk)
            if pos==0:
                block[:len(start)] = start
            if pos+chunk==size:
                block[-len(end):] = end
            sha.update(block)
            idx.write(json.dumps(dict(offset=pos, size=chunk, received=stamp, monotonic_ns=pos+1))+'\n')
    meta = dict(boot_id=TOKEN, bytes=size, started=stamp, first_byte=stamp, last_byte=stamp, updated=stamp,
                attached=stamp, state='size-limit', privacy=API['LOCAL_PROFILE'], byte_limit=size,
                redacted_lines=1, device_seen=True, banner=True, sha256=sha.hexdigest(),
                max_gap_ns=chunk, after_gap_offset=chunk)
    (folder/'xnu-usb.json').write_text(json.dumps(meta))
    tracemalloc.start()
    rows, info = API['load_capture'](folder,meta)
    result = API['summarize'](rows,True)
    _,peak = tracemalloc.get_traced_memory()
    tracemalloc.stop()
    assert info['oversized_lines']==1 and result['lines']==[1,3]
    assert result['springboard_sigtrap']['n']==1 and peak < 8*1024**2
    print(f'PASS synthetic sparse 512 MiB, streaming digest and index, Python traced peak {peak//1024} KiB')


def terminal_panic(tmp):
    """Only in the temporary fixture. No hardware evidence is created or published."""
    reader=runpy.run_path(str(ROOT/'work/full74/bootresult.py'))
    globals_=API['audit'].__globals__
    old=globals_['WORK']
    scratch=tmp/'synthetic-session'
    folder=scratch/'full74/out'/TOKEN
    folder.mkdir(parents=True)
    def put(name, data):
        (folder/name).write_text(json.dumps(data))
    image=b'synthetic-only'
    sha=hashlib.sha256(image).hexdigest()
    kernel='4'*64
    stamp=BASE.isoformat()
    boot=dict(machine='PLR110',donor='D74AP',build='22G100',nonce=TOKEN,image_bytes=len(image),
              kernel=kernel,image_sha256=sha,payload=dict(kernel_args=['plr-ui-lag=1'],
              gpuaddon_checks=dict(local_ui=True)))
    receipt=dict(requested_nonce=TOKEN,kernel=kernel,image=sha,partition_writes_requested=False,
                 mode='boot-and-serve',phase='fastboot-boot',when=stamp)
    put('boot.json',boot)
    put('submitted.json',receipt)
    (folder/'boot.img').write_bytes(image)
    raw=b'panic(cpu 3 caller 0x456): '+SECRET.encode()+b'\n'
    first=b'PLR FIRST panic(cpu 0 caller 0xAAA): '+SECRET.encode()+b' primary\r\n'
    start=API['BANNER']+b'\r\nFXUI damaged '+first+b'FXLOG invalid '+raw

    def generate(data, *, changes=None, outcome='panic-observed'):
        (folder/'xnu.log').write_bytes(data)
        index=[dict(offset=i,size=min(7,len(data)-i),received=stamp,monotonic_ns=i+1)
               for i in range(0,len(data),7)]
        (folder/'xnu-rx.jsonl').write_text(''.join(json.dumps(r)+'\n' for r in index))
        observed=reader['inspect_xnu'](folder/'xnu.log')
        found={k:observed[k+'_panic']['offset'] for k in ('first','raw') if k+'_panic' in observed}
        metadata=dict(boot_id=TOKEN,bytes=len(data),device_seen=True,banner=True,attached=stamp,
                      state='disconnected',started=stamp,first_byte=stamp,last_byte=stamp,updated=stamp,
                      max_gap_ns=7,after_gap_offset=7,privacy=API['LOCAL_PROFILE'],
                      byte_limit=API['LOCAL_CAP'],sha256=hashlib.sha256(data).hexdigest(),redacted_lines=0)
        if found:
            metadata.update({k+'_panic_offset':v for k,v in found.items()})
            metadata['panic_offset']=found.get('first',found.get('raw'))
        metadata.update(changes or {})
        put('xnu-usb.json',metadata)
        report=dict(boot_id=TOKEN,image=sha,simulation=False,phase='xnu-cdc',outcome=outcome,
                    capture=metadata,xnu=observed,updated=stamp)
        put('boot-result.json',report)
        return report

    try:
        globals_['WORK']=scratch
        for end, expected in [(raw,{'raw':len(start)}),(first,{'first':len(start)}),
                             (raw+first,{'raw':len(start),'first':len(start+raw)}),
                             (first+raw+first,{'first':len(start),'raw':len(start+first)})]:
            generate(start+end)
            verified=API['audit'](TOKEN)
            capture=verified['primary']['capture']
            assert capture['outcome']=='panic-observed' and capture['verified_panic_offsets']==expected
            assert verified['hardware_acceptance']=='unverified' and SECRET not in json.dumps(verified)
        generate(start,outcome='capture-ended',changes=dict(state='disk-limit',filesystem_free_bytes=1))
        info=API['audit'](TOKEN)['primary']['capture']
        assert info['outcome']=='capture-ended' and info['state']=='disk-limit'
        assert 'verified_panic_offsets' not in info and info['reserve_bytes']==2*1024**3
        for ending in (b'',raw.rstrip(),first.rstrip(),first+b'incomplete',b'prefix '+first,
                       b'FXLOG '+first,b'FXUI v2 '+raw,b'PLR FIRST panic(cpu 1 caller \n'):
            generate(start+ending)
            rejects('audit',TOKEN)
        generate(start+raw,outcome='capture-ended')
        rejects('audit',TOKEN)
        for edit in (dict(state='receiving'),dict(state='collector-error'),dict(state='disk-limit'),
                     dict(timing_error='synthetic'),dict(sha256='0'*64),dict(panic_offset=len(start)),
                     dict(raw_panic_offset=True),dict(first_panic_offset=0),dict(simulation=True),
                     dict(error='synthetic'),dict(panic_offset=len(start+raw)+1)):
            generate(start+raw+first,changes=edit)
            rejects('audit',TOKEN)
        for field,value in [('offset',len(start+first)),('text',SECRET)]:
            record=generate(start+first+first)
            record['xnu']['first_panic'][field]=value
            put('boot-result.json',record)
            rejects('audit',TOKEN)
        record=generate(start+first)
        put('boot-result.json',{**record,'simulation':True})
        rejects('audit',TOKEN)
        put('boot-result.json',record)
        sim=folder/'SIMULATION.txt'
        sim.touch()
        rejects('audit',TOKEN)
        sim.unlink()
        put('submitted.json',{**receipt,'simulation':True})
        rejects('audit',TOKEN)
        put('submitted.json',receipt)
        idx=folder/'xnu-rx.jsonl'
        idx.write_bytes(idx.read_bytes()[:-1])
        rejects('audit',TOKEN)
    finally:
        globals_['WORK']=old
    print('PASS synthetic terminal panic, independent complete headers, RX splits, capture reasons and rejection paths')


synthetic()
SCRATCH.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(dir=SCRATCH) as tmp:
    artifacts(Path(tmp))
    local_ui(Path(tmp))
    terminal_panic(Path(tmp))
    if '--local' in sys.argv:
        stress(Path(tmp))
print('PASS synthetic session windows, local UI profile, RX boundaries, privacy and rejection paths')
if '--local' in sys.argv:
    old = API['audit'](API['LEGACY'], legacy=True)['primary']
    assert old['capture']['integrity'] == 'legacy_no_reference_sha'
    assert old['observations']['backboardd_sigbus']['n'] == 12
    folder = ROOT / 'work/r59-scratch/device-9cd56ad020ba9e18/late-cdc-20261220-060840'
    report = API['audit']('9cd56ad020ba9e18', folder)
    a, b = report['primary'], report['continuation']
    assert not b['capture']['provisional'] and b['contiguous'] is False
    assert a['observations']['gpu']['f1_16_64_512']['total_us']['median'] == 4969
    assert b['observations']['ui']['backboardd']['watchdog_success']['unobserved_numbers'] == 2203
    assert b['windows']['gap']['uncertain_lines'] == [9800, 9811]
    assert b['windows']['replay']['gpu']['posted_last'] == 219136
    assert b['windows']['post_gap']['springboard_sigtrap']['n'] == 5
    assert b['observations']['apfs']['diagnostic_lines_by_function']['obj_checksum_verify'] == 848
    assert b['observations']['apfs']['explicit_errno92']==864
    assert b['windows']['post_gap']['apfs']['explicit_errno92']==861
    assert b['observations']['apfs']['first_last_diagnostic_line']['enospc']==[19376,19377]
    print('PASS local archived R56+ aggregate and separate R59 capture + continuation')
