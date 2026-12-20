#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""R60 generated emitter -> synthetic CDC -> private sink -> UI analyzer. No devices."""
from pathlib import Path
import argparse
import copy
import hashlib
import io
import json
import os
import re
import runpy
import stat
import subprocess
import sys
import tempfile
import time
from unittest.mock import patch

if not __debug__: raise SystemExit('assertions required')
HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[2]
S=ROOT/'port-full74/device/scripts'
K=S.parent/'package'
scratch=ROOT/'work/r60-scratch/stream'
scratch.mkdir(parents=True,exist_ok=True)
sys.path.insert(0,str(ROOT/'work/full74'))
import xnuusb
import plrui
import plrlogprivacy as wire

build=runpy.run_path(str(S/'build-plr-userspace.py'))
tool=runpy.run_path(str(ROOT/'tools/check-plr-ui.py'))
session=tool['session']
N=len(wire.UI_NAMES)
CANARY='QMI timeout canary@invalid.test +000001234 UUID-fixture\n中文 🛜 ( ) \\x00 []\r\t  '
BANNER=b'PLR XNU USB CDC ACM v1\r\n'
USB=b'QCOM USB LOSS overflow=0 contention=23 transport=1\nQCOM USB LOSS overflow=0 contention=330 transport=3\n'
TEST='badcafe0badcafe1'
def compile_test(base):
    src=build['make_logdump_source'](True)
    assert all(w not in src for w in ('plrLogBody','kDefaultProcesses','plausible(','noisy(','loadProcesses','imagePath('))
    assert b'PlrLogPrivacy.h' in build['make_logdump_source'](False).encode()
    (base/'generated.m').write_text(src)
    exe=base/'emit'
    subprocess.run(['xcrun','clang','-O2','-g','-Wall','-Werror','-fobjc-arc','-framework','Foundation',
                    '-I',base,'-I',K,'-fsanitize=address,undefined','-fno-sanitize-recover=all',
                    HERE/'test-ui-stream.m','-o',exe],check=True)
    return exe

def exercise(exe):
    subprocess.run([exe,'failure'],stdout=subprocess.DEVNULL,timeout=5,check=True)
    slow=subprocess.check_output([exe,'slow'],timeout=30)
    observed=plrui.Health()
    for row in slow.splitlines(): observed.feed(row)
    assert observed.flow['blocked'] and observed.messages.count['messages']==N+10+768
    assert observed.flow['peak_us'] and not observed.flow['write_errors']
    print('PASS failing console does not increment sent, and 512-slot backpressure drains without emitter drops')
    original=subprocess.check_output([exe],timeout=30)
    assert b'flags=120 log=1 trace=1 objc=1 monitor=1' in original
    assert b'protected' not in original and b'redacted' not in original
    lines=original.splitlines()
    frames=[r for r in lines if r.startswith(b'FXUI ')]
    assert all(len(r)<=254 and wire.ui_frame(r) for r in frames)
    assert all(wire.ui_metric(r) for r in lines if r.startswith(b'PLR ui'))
    extreme=subprocess.check_output([exe,'extreme'],timeout=5).splitlines()
    one=plrui.Messages()
    for r in extreme: msg=one.feed(r)
    assert msg['sequence']==msg['mach_ticks']==msg['thread_id']==2**64-1 and msg['pid']==-2**31
    assert msg['source']=='canary' and msg['text']=='Z'
    local=io.StringIO()
    diag=tool['Diagnostics'](local)
    for raw in lines: diag.feed(raw)
    rows=[json.loads(line) for line in local.getvalue().splitlines()]
    assert len(rows)==N+10+768
    assert tuple(r['source'] for r in rows[:N])==wire.UI_NAMES
    assert all(m['text']==CANARY and m['kind']=='error' and m['thread_id']==0x87654321fedcba98
               and m['mach_ticks']==0xfedcba9876543210 for m in rows[:N])
    assert rows[N]['source']=='Unknown-⚙️' and rows[N]['text']=='trailing spaces   '
    assert rows[N+1]['source']=='' and rows[N+1]['text'].encode('utf8','surrogateescape')==b'invalid\xff\x80'
    assert rows[N+2]['text']=='' and rows[N+2]['formatted'] and rows[N+2]['kind']=='fault'
    assert rows[N+3]['text']=='trace\nline'
    assert all(r['text']=='before\0after 🧪' for r in rows[N+4:N+6])
    assert all(not r['formatted'] for r in rows[N+6:N+8])
    assert rows[N+9]['text']=='A'*32768
    assert all(m['text']=='rapid context' for m in rows[-768:])
    summary=diag.summary()
    assert 'canary' not in json.dumps(summary) and 'Unknown-' not in json.dumps(summary)
    health=summary['health']
    assert health['last_flow']['entries']==len(rows) and health['last_flow']['format_failed']==2
    assert health['last_flow']['exceptions']==1 and health['last_heartbeat']['missing']==1
    assert health['last_stream_event']['event']==2 and health['last_flow']['write_errors']==0
    assert len(health['by_source_at_last_report'])==N+1 and not health['completed_sequence_gaps']
    assert not any(x['missing_at_report'] or x['extra'] for x in health['by_source_at_last_report'].values())
    assert health['decoder']['messages']==len(rows) and health['decoder']['format_unavailable']==2
    print(f'PASS production callback, {N} named + other, {len(rows)} records / {len(frames)} frames, 32 KiB, DEBUG, raw ticks, errors, embedded NUL, rapid burst')
    return original

def loss(original):
    lines=original.splitlines()
    def inspect(skip):
        h=plrui.Health()
        for line in lines:
            if not skip(line): h.feed(line,1)
        h.messages.drop()
        return h.report(80_000_000_001)
    h=inspect(lambda line: b'src=2 pid=25 n=100 ' in line)
    assert h['completed_sequence_gaps']=={'SpringBoard':1}
    assert h['by_source_at_last_report']['SpringBoard']['missing_at_report']==1
    assert 'heartbeat_stale' in h['warnings'] and 'fragment_loss' not in h['warnings']
    h=inspect(lambda line: b'pid=24 ' in line and b' i=5 ' in line)
    assert h['decoder']['incomplete']==1 and h['decoder']['orphan'] and 'fragment_loss' in h['warnings']
    h=inspect(lambda line: b'src=2 pid=25 n=769 ' in line)
    assert not h['completed_sequence_gaps'] and h['by_source_at_last_report']['SpringBoard']['missing_at_report']==1
    m=plrui.Messages()
    row=next(line for line in lines if b'rapid context' in line)
    assert not m.feed(row[:-2]) and m.count['malformed']==1
    old=b'FXUI v1 us=12 src=4 pid=1 n=1 k=1 i=0 end=1 cut=0 legacy'
    assert m.feed(old)['text']=='legacy'
    print('PASS whole-event loss between and after sequences, malformed/truncated fragments, heartbeat age and legacy v1')

def epochs(original):
    h=plrui.Health()
    for r in original.splitlines(): h.feed(r,10)
    def sample(slot,t):
        return (f"PLR uilag v1 ms={t+100} touch={t} slot={slot} fg=1 pre=0 span=100 n=4 "
                "cpu=1 cs=1 run=1 queue=0 wait=3 hint=1 age=8 rq=0 gap=25").encode()
    for i in range(6): h.feed(sample(i,500))
    assert h.report()['active_slots']==list(range(6))
    h.feed(b'PLR exec 123 backboardd')
    h.feed(b'PLR exec 124 SpringBoard')
    assert h.report()['active_slots']==[1]
    for i in range(3): h.feed(sample(i,580))
    assert h.report()['missing_after_touch']==list(plrui.SLOTS[3:])
    h.feed(b'FXLOG local stream open all=1 labels=42 flags=120 log=1 trace=1 objc=1 monitor=1')
    h.feed(b'PLR uistream v1 us=14100000 callbacks=0 errors=0 missing=0 last_us=0',70)
    h.feed(b'PLR uistream v1 us=114100000 callbacks=0 errors=0 missing=0 last_us=0',80)
    r=h.report(90)
    assert not r['current_epoch_messages'] and r['all_slots_ever']==list(range(6))
    assert set(('no_completed_messages','no_stream_callbacks','callbacks_stalled'))<=set(r['warnings'])
    assert not r['active_slots']
    for i in range(6): h.feed(sample(i,12000))
    h.feed(sample(2,14500))
    assert h.report()['active_slots']==[2]
    h.feed(b'PLR gpuack v1 us=810000 client=3 role=1 rc=e00002c7')
    assert 'gpu_registration_rejected' in h.report()['warnings']
    h.feed(b'PLR exec 125 backboardd')
    assert not h.report()['gpu_ack']
    for pid in (123,125):
        line=(f"FXUI v1 us=777777 src=1 pid={pid} n=1 k=1 i=0 end=1 cut=0 "
               "PLR gputhread v1 us=777776 role=2 status=0 tid=9876 n=1").encode()
        h.feed(line)
        assert bool(h.report()['gpu_threads'])==(pid==125)
    def registration(status,n):
        h.feed((f"FXUI v1 us=777777 src=1 pid=125 n={n} k=1 i=0 end=1 cut=0 "
                f"PLR gputhread v1 us=777776 role=2 status={status} tid=9876 n={n}").encode())
    for i in range(6): h.feed(sample(i,16000))
    for ms in range(16500,47500,500):
        for i in range(3): h.feed(sample(i,ms))
        registration(1,ms)
    stale=h.report()
    assert stale['active_slots']==[0,1,2] and 'interaction_slots_missing' in stale['warnings']
    assert stale['gpu_unresolved_status']=={'2':1}
    registration(4,50000)
    assert h.report()['gpu_unresolved_status']=={'2':1}
    for error in (2,3,0):
        registration(error,50001)
        assert h.report()['gpu_unresolved_status']==({'2':error} if error else {})
    assert wire.ui_metric(b'PLR wlan v3 sample=1 short=1 prefix=0 stale=0 busy=0')
    print('PASS stale heartbeat, silent callbacks, recent touch and PID resets, GPU rebind')

def prepare(folder):
    folder.mkdir()
    (folder/'boot.json').write_text(json.dumps(dict(nonce=folder.name,machine='PLR110',build='22G100',donor='D74AP',
        payload=dict(kernel_args=['plr-ui-lag=1'],gpuaddon_checks=dict(local_ui=True)))))
    assert xnuusb.local_ui_profile(folder)
    return dict(bytes=0,banner=False,boot_id=folder.name,attached=xnuusb.now(),started=xnuusb.now(),device_seen=True)

def transfer(base,original):
    folder=base/TEST
    stats=prepare(folder)
    stats['attached']=stats['started']
    sample=BANNER+USB+original.replace(b'\n',b'\r\n')+b'FXLOG 1.234 CommCenter[7] QMI timeout canary@invalid.test\nend\xff'
    it=iter(range(0,len(sample),7))
    def read(fd,n):
        assert fd==-22 and n>=7
        x=next(it,None)
        return b'' if x is None else sample[x:x+7]
    actual=os.read
    def dispatch(fd,n): return read(fd,n) if fd==-22 else actual(fd,n)
    def publish(state):
        stats.update(state=state,updated=xnuusb.now())
        assert 'canary' not in json.dumps(stats)
        assert (folder/'xnu.log').stat().st_size==stats['bytes']
    with patch.object(os,'read',side_effect=dispatch), patch.object(xnuusb.select,'select',return_value=([-22],[],[])):
        state=xnuusb.receive(-22,folder,stats,publish,15)
    publish(state)
    assert state=='disconnected' and stats['redacted_lines']==0 and stats['banner'] and 'panic_offset' not in stats
    assert stats['privacy']=='plr-local-ui-v1' and stats['byte_limit']==32*1024**3
    assert (folder/'xnu.log').read_bytes()==sample and stats['sha256']==hashlib.sha256(sample).hexdigest()
    for f in ['xnu.log','xnu-rx.jsonl','live.log']: assert stat.S_IMODE((folder/f).stat().st_mode)==0o600
    assert b'canary@invalid.test' in (folder/'live.log').read_bytes()
    h=stats['ui_health']
    assert h['usb_lost_bytes_last_cumulative']==dict(overflow=0,contention=330,transport=3)
    assert h['decoder']['messages']==N+10+768 and 'secondary_view_error' not in h
    assert h['capacity_remaining_bytes']==stats['byte_limit']-len(sample)
    # This is a synthetic receive-only folder, never create a boot receipt or an image.
    (folder/'xnu-usb.json').write_text(json.dumps(stats))
    rows,info=session['load_capture'](folder,stats)
    assert info['incomplete_tail_bytes']==4 and info['bytes']==len(sample)
    assert sum(1 for _ in rows)==sample.count(b'\n')
    print(f"PASS 7-byte CDC reads -> SHA/RX index -> exact {len(sample)} B, no redaction, independent private view, cumulative USB losses")

def load(exe,base):
    data=subprocess.check_output([exe,'load'],timeout=30)
    view=plrui.LocalView(base,xnuusb.LOCAL_UI_LIMIT)
    start=time.perf_counter()
    for i in range(0,len(data),16384): view.record(data[i:i+16384])
    view.flush()
    elapsed=time.perf_counter()-start
    assert not view.failed and view.health.messages.count['messages']==50000
    print(f'PASS local synthetic decode and live view {len(data)} B in {elapsed:.3f} s ({len(data)/elapsed/1e6:.2f} MB/s), not a hardware rate')

def large(exe,base):
    """Use the real frame writer, with a UTF-8 sequence spanning two decode blocks."""
    folder=base/'large'
    folder.mkdir()
    raw=subprocess.check_output([exe,'large'],timeout=30)
    private=io.StringIO()
    view=plrui.LocalView(folder,xnuusb.LOCAL_UI_LIMIT)
    reader=tool['Diagnostics'](private)
    for i in range(0,len(raw),16383): view.record(raw[i:i+16383])
    view.flush()
    for line in io.BytesIO(raw):
        reader.feed(line[:-1])
        assert len(reader.messages.bytes)<=plrui.IN_MEMORY
    for decoder in [reader.messages,view.health.messages]:
        assert decoder.count['messages']==2 and decoder.count['streamed_large']==1
        assert decoder.file is None and not decoder.count['incomplete']
    with (folder/'live.log').open('rb') as src:
        live=[json.loads(x.split(b'FXUI ',1)[1]) for x in src]
    decoded=[json.loads(x) for x in private.getvalue().splitlines()]
    assert live==decoded and live[1]['text']=='next'
    expect=bytearray(b'x'*(8*1024*1024+337))
    expect[65535:65541]='测试'.encode()
    expect[-5:]=b'\n\0\xff"\\'
    assert live[0]['text'].encode('utf-8','surrogateescape')==expect
    assert live[0]['source']=='unknown-long' and 'unknown-long' not in json.dumps(view.health.report())
    # The terminal view uses the same private spill strategy. Verify that
    # the complete event is printed once even across a UTF-8 chunk boundary.
    watch=folder/TEST
    watch.mkdir()
    (watch/'xnu.log').write_bytes(raw)
    cmd=[sys.executable,'-B',ROOT/'tools/watch-ios-log.py','--once','--out',folder,'--boot',TEST,'--color','never']
    data=subprocess.check_output([*cmd,'--proc','unknown-long'])
    assert data.count(b'FXUI us=')==1 and data.count(b'\n')==1 and b'unknown-long[' in data
    assert (expect[:-5]+b'\\n\\x00\\xff"\\\n') in data and b'unassembled' not in data
    assert subprocess.check_output([*cmd,'--raw'])==raw
    with patch.object(plrui,'IN_MEMORY',1024):
        interrupted=plrui.Health(folder)
        for line in raw[:9000].splitlines()[:-1]: interrupted.feed(line)
        partial=interrupted.messages.file
        assert partial and not partial.closed
        interrupted.messages.restart()
        assert partial.closed and interrupted.messages.count['incomplete']==1
    print('PASS >8 MiB original event, split UTF-8, invalid bytes, private and live JSON, interrupted stream cleanup')

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--load',action='store_true')
    args=parser.parse_args()
    with tempfile.TemporaryDirectory(dir=scratch) as raw:
        base=Path(raw)
        exe=compile_test(base)
        data=exercise(exe)
        loss(data)
        epochs(data)
        transfer(base,data)
        if args.load:
            load(exe,base)
            large(exe,base)
if __name__=='__main__': main()
