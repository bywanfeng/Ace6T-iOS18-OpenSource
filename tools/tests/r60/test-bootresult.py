#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline chunk, size and attribution checks. No device or port module imported."""
import json
from pathlib import Path
import runpy
import sys
import tempfile
import tracemalloc
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
FULL = ROOT/'work/full74'
SCRATCH = ROOT/'work/r60-scratch/session'
API = runpy.run_path(str(FULL/'bootresult.py'))
if not __debug__ or sys.argv[1:] not in ([], ['--local']):
    raise SystemExit('run without -O, optional --local')

FIRST = (b'PLR FIRST panic(cpu 1 caller 0x123): userspace watchdog timeout: '
         b'no successful checkins from SpringBoard (1 induced crashes)\n')
RAW = b'panic(cpu 3 caller 0x456): synthetic'
REPLY = b'watchdog poll for service backboardd returned successfully\n'
FAKE = (b'CANARY PLR exec 1 launchd PLR exec 13 SpringBoard '
        b'PLR110 display: first original-family queue retirement '
        b'PLR exit request 13 SpringBoard wait-status=6 '
        b'PLR FIRST panic(cpu 1 caller 0x123): panic(cpu 2 caller 0x234): ' + REPLY)
QUOTED = (b'FXUI v2 clipped '+FAKE+b'FXLOG 1.234 mock[1] '+FAKE+
          b'prefix FXUI '+FAKE+b'FXLOG invalid '+b'a'*130+FAKE)
GAUGE = b'PLR battery n=2 soc=50 mV=3900 mA=-12 dK=2900 remaining=1000 full=2000 flags=ab'
EXT = b' ext=1 chg=0 pmic=1/2/5000mV/1000mA ncc=2000 rawext=1'
FAILED = b'PLR battery read failed reg=1 errors=2 samples=7\n'


def gauges():
    old, modern = GAUGE+b'\n', GAUGE+EXT+b'\r\n'
    for good in (old,modern):
        failed = API['power_trace'](good+FAILED)
        assert failed['last_sample']['offset']==0 and failed['last_error']['offset']==len(good)
        assert failed['sample_lines']==1
        recovered = API['power_trace'](good+FAILED+good)
        assert recovered['last_sample']['offset']==len(good+FAILED)
        assert recovered['last_error']['offset']==len(good) and recovered['sample_lines']==2
    row = API['power_trace'](modern)['last_sample']
    assert row['pmic_mv']==5000 and row['pmic_ma']==1000 and row['ncc']==2000 and row['raw_external']==1
    assert API['power_trace'](modern.replace(b'rawext=1',b'rawext=-1'))['last_sample']['raw_external']==-1
    for end in (EXT,EXT[:-1]+b'\n',EXT+b' unexpected\n',b' ext=1\n',EXT[:-1]+b'2\n'):
        assert 'last_sample' not in API['power_trace'](GAUGE+end)


def events(parts):
    stream = API['PanicStream']()
    matches = [event for chunk in parts for event in stream.feed(chunk)]
    matches += stream.finish()
    assert stream.offset == sum(map(len, parts))
    return matches


def edges():
    for payload, expected in [
            (QUOTED, []),
            (QUOTED+FIRST, [('first',len(QUOTED))]),
            (QUOTED+RAW, [('raw',len(QUOTED))]),
            (QUOTED+FIRST+RAW, [('first',len(QUOTED)),('raw',len(QUOTED+FIRST))]),
            (RAW+b'\n'+QUOTED+FIRST+FIRST, [('raw',0),('first',len(RAW+b'\n'+QUOTED))]),
            (b'FXUI'+b'x'*512+RAW, []),
            (b'FXLOG'+b'x'*512+FIRST.rstrip(), [])]:
        for i in range(len(payload)+1):
            assert events([payload[:i],payload[i:]]) == expected
        assert events([bytes([c]) for c in payload]) == expected


def state(reason):
    return dict(events=[[None,'xnu_capture',dict(state=reason,bytes=1)]],phase='xnu-cdc',
                requested_nonce='synthetic',image='synthetic',log='roundtrip-test.json')


def short(folder):
    log = folder/'xnu.log'
    for data in [QUOTED, b'FXUI damaged '+FAKE.rstrip(),
                 b'FXLOG '+b'x'*8192+FAKE.rstrip(), b'FXUI '+b'1'*5000+b' '+FAKE]:
        log.write_bytes(data)
        report = API['snapshot'](folder,state('disk-limit'))
        assert report['outcome']=='capture-ended' and report['desktop_confirmed'] is None
        assert '2 GiB' in API['brief'](report)
        x = report['xnu']
        assert not x['first_offsets'] and not x['lifecycle'] and not x['watchdog']
        assert x['bytes']==len(data) and 'CANARY' not in json.dumps(x)
        assert log.read_bytes()==data
    log.write_bytes(FIRST+QUOTED+RAW)
    report = API['snapshot'](folder,state('time-limit'))
    assert report['outcome']=='panic-observed' and report['xnu']['raw_panic']['offset']==len(FIRST+QUOTED)
    assert 'CANARY' not in json.dumps(report)
    log.write_bytes(b'PLR exec '+b'9'*5000+b' SpringBoard\n')
    assert API['inspect_xnu'](log)['projection']['oversized_records']==1


def large(folder):
    log = folder/'xnu.log'
    at = {}
    with log.open('wb') as f:
        def emit(key, line):
            at[key] = f.tell()
            f.write(line)
        f.write(QUOTED)
        emit('launchd',b'PLR exec 1 launchd\n')
        emit('bb',b'PLR exec 7 backboardd\n')
        emit('reply',REPLY)
        emit('error',b'PLR IOAcceleratorES unavailable rc=2\n')
        emit('lost',b'QCOM USB LOSS n=2\n')
        emit('gauge',GAUGE+EXT+b'\n')
        emit('failed_gauge',FAILED)
        emit('first',FIRST)
        # A single oversized FXLOG crosses many read boundaries. A fake raw
        # panic near the end must not leak through the final 48-byte overlap.
        f.write(b'FXLOG ')
        f.seek(64*1024**2-16)
        f.write(FAKE)
        for _ in range(API['_MAX_RECORDS']+128):
            f.write(b'PLR panel T7 +\n')
        emit('latest',b'PLR exec 8 backboardd\n')
        emit('task',b'PLR task T9 backboardd p8 running\n')
        f.write(QUOTED)
        emit('stack',b'PLR active T9 backboardd err=0 12345678\n')
        emit('exec',b'PLR exec 21 SpringBoard\n')
        emit('note',b'PLR SBnote pid=21 src=CF slot=1 cut=0 msg=test\n')
        emit('exit',b'PLR exit request 21 SpringBoard wait-status=6\n')
        emit('trace',b'PLR SpringBoard pid=21 sig=6 base=123 cacheSlide=0\n')
        f.write(QUOTED+b' PC 12345678\n')
        emit('check',b'checkin with service: SpringBoard (1 induced crashes) returned not alive with context:\n')
        f.write(b'unresponsive dispatch queue(s): sample\n')
        emit('copy',b'PLR110 display: first successful CPU copy\n')
        emit('raw',RAW)
    before = log.stat()
    tracemalloc.start()
    with patch.object(Path,'read_bytes',side_effect=AssertionError('whole-file read')):
        result = API['snapshot'](folder,state('time-limit'))
        lines = API['brief'](result)
        try:
            API['_metadata_bytes'](log)
        except ValueError:
            pass
        else:
            raise AssertionError('oversized metadata accepted')
    peak = tracemalloc.get_traced_memory()[1]
    tracemalloc.stop()
    x = result['xnu']
    assert before.st_mtime_ns==log.stat().st_mtime_ns and before.st_size==x['bytes']
    assert 'CANARY' not in lines and 'CANARY' not in json.dumps(x)
    assert result['outcome']=='panic-observed' and x['next_unconfirmed']=='springboard-reply'
    assert x['projection']['evicted_records']>0 and x['projection']['oversized_records']==1
    assert x['first_offsets']==dict(launchd=at['launchd'],backboardd_exec=at['bb'],
                                    backboardd_reply=at['reply'],copy=at['copy'],springboard_exec=at['exec'])
    assert x['first_component_error']['offset']==at['error'] and x['usb_loss_record']['offset']==at['lost']
    assert x['power']['last_sample']['offset']==at['gauge']
    assert x['power']['last_error']['offset']==at['failed_gauge']
    assert x['first_panic']['offset']==at['first'] and x['raw_panic']['offset']==at['raw']
    assert x['first_panic']['watchdog_service']=='SpringBoard'
    assert x['watchdog']['backboardd']['last_reply']==at['reply']
    assert x['watchdog']['backboardd']['reply_seen_since_latest_exec'] is False
    assert x['latest_exec']['backboardd']==at['latest']
    stack = x['latest_samples']['backboardd']
    assert stack['task_offset']==at['task'] and stack['offset']==at['stack']
    sb = x['springboard']
    assert sb['sigabrt']==sb['paired_exits']==1
    assert sb['first_abort']['exec_offset']==at['exec'] and sb['runs'][0]['exit_offset']==at['exit']
    assert sb['latest_exec']==sb['runs'][0] and sb['notes'][0]['offset']==at['note']
    assert x['exit_stacks'][0]['offset']==at['trace'] and x['exit_stacks'][0]['addresses']==[]
    assert x['unresponsive_queues']['SpringBoard']['offset']==at['check']
    assert peak < 10*1024**2
    print(f'PASS synthetic 64 MiB span, stream and projection peak {peak//1024} KiB (tracemalloc)')


def archived():
    for nonce in ('f32ca18d2e079845','9cd56ad020ba9e18'):
        folder = FULL/'out'/nonce
        log = folder/'xnu.log'
        reference = json.loads((folder/'boot-result.json').read_text())['xnu']
        small = API['inspect_xnu'](log)
        with log.open('rb') as f:
            view = API['_Projection']()
            view.scan(f,log.stat().st_size)
            projected = view.report(f,log.stat().st_size)
        for key in ('bytes','first_offsets','latest_exec','watchdog','last','next_unconfirmed',
                    'springboard','lifecycle','application_scan','cs_reads','unresponsive_queues'):
            assert reference.get(key)==small.get(key)==projected.get(key), key
        assert small.get('power')==projected.get('power')
        if nonce=='9cd56ad020ba9e18':
            assert small['power']['sample_lines']==12
            late = ROOT/'work/r59-scratch/device-9cd56ad020ba9e18/late-cdc-20261220-060840/xnu.log'
            assert API['inspect_xnu'](late)['power']['sample_lines']==10
    print('PASS local R56+ and R59 archived boot summaries, normal and projected readers')


edges()
gauges()
SCRATCH.mkdir(parents=True,exist_ok=True)
with tempfile.TemporaryDirectory(dir=SCRATCH) as temp:
    short(Path(temp))
    large(Path(temp))
print('PASS synthetic panic chunks, quoted messages, watchdog, raw offsets and clipped records')
if '--local' in sys.argv:
    archived()
