#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Synthetic stream including delayed and concurrent observations. No device."""
from pathlib import Path
import hashlib
import io
import json
import os
import random
import runpy
import sys
import tempfile
from unittest.mock import patch

if not __debug__:
    raise SystemExit('assertions required')
root=Path(__file__).resolve().parents[3]
api=runpy.run_path(str(root/'tools/check-plr-lag.py'))
Select, Join, Segments = (api[k] for k in ('Selection','Join','Intervals'))
session, ui=api['SESSION'], api['UI']
catalog = (dict(build='22G100',product='iPhone15,3',max_slide=0x4000000,
                ranges=[[0x180100000,0x180104000,'fixture.dylib']]),[0x180100000])
clock=4_000_000


def event(body, n=1, stamp=clock, src=4):
    return (f'FXUI v2 us={stamp} src={src} pid=12 n={n} type=400 mt=34 tid=55 lv=0 i=0 end=1 z={len(body):02x} '.encode()+body)


def feed(lines):
    one = Select()
    for line in lines:
        one.feed(line)
    two=Join(one,catalog)
    for line in lines:
        two.feed(line)
    report=dict(**one.summary(),**two.summary())
    return json.loads(json.dumps(report,allow_nan=False))


def statrow(kind,total=25, sample=17, peak=33000):
    return (f'PLR gapstat v1 sample={sample} kind={kind} total={total} lt17=20 lt34=5 lt50=0 lt100=0 lt500=0 '
            f'lt1000=0 lt5000=0 ge5000=0 peak_us={peak}').encode()


pending=b'PLR gap v1 f=19 hid=4 kind=3 phase=2 input_us=1100000 retire_us=1000000 gap_us=300000 age_us=200000'
complete=b'PLR gap v1 f=20 hid=4 kind=2 phase=2 input_us=1100000 retire_us=2200000 gap_us=1200000 age_us=1100000'
edge=b'PLR uiedge v1 slot=1 kind=1 us=1050000 wait_us=500000 pid=12 tid=17 peer=49 phase=1'
stack=(b'PLR uistall v1 slot=1 kind=1 us=1050000 wait_us=500000 pc=180101000 lr=180101008 base=100000000 '
       b'slide=1000 frames=3 err=0 bt=180101000,180101008,100004000,0')
returned=edge.replace(b'500000 pid',b'750000 pid').replace(b'phase=1',b'phase=2')
back=stack.replace(b'PLR uistall ',b'PLR uiwait ').replace(b'500000 pc',b'750000 pc')
metal=b'PLR gputime v1 us=1720000 stage=5 duration_us=120000 n=7'
gpu=b'PLR gpuwait v1 role=1 stage=3 client=20 hid=4 us=1780000 gate_us=30000 call_us=120000 fence=111 rc=0 why=2'
ram=b'PLR ramio v1 us=2120000 op=1 blocks=8 gate_us=10000 work_us=190000 rc=4'
motion=b'PLR swipe v1 n=19 f=20 hid=52 phase=2 hid_us=2180000 valid_us=2190000 start_us=2193000 post_us=2199000 retire_us=2200000 mode=2'
scheduler=b'PLR uilag v1 ms=1800 touch=1200 slot=1 fg=1 pre=0 span=500 n=3 cpu=18 cs=4 run=1 queue=2 wait=3 hint=0 age=12 rq=19 gap=3'
waits=[edge,stack,returned,back]
lines=[edge,stack,pending,returned,back,ram,gpu,complete,motion,scheduler,event(metal),
       event(edge,2),event(complete,3),event(metal,4,src=19),event(metal,5,stamp=1200000),
       b'FXLOG 123.000 Preferences[12] '+gpu, b'PLR uiwaitloss v1 slot=1 lost=2',
       statrow(0),statrow(1),statrow(2),statrow(2,sample=18),statrow(1,total=500)]
report=feed(lines)
assert report['sparse_reports']['pending']==report['sparse_reports']['retired']==1
assert len(report['windows'])==1
w=report['windows'][0]
assert w['elapsed_us']==1100000 and not w['pending'] and w['frame']==20
assert w['matching_retirement']['input_to_validation_us']==1090000 and not w['matching_retirement']['same_input']
assert w['scheduler_max_rq_samples']['Preferences']['rq']==19
r=w['intervals']
# IPC 1.10..1.80, Metal 1.72..1.84, GPU 1.78..1.93, Data 2.12..2.20
assert r['any_sample']==dict(observed_union_us=910000, records=5, omitted=0),r
assert r['IPC.Preferences']==dict(observed_union_us=700000, records=2, omitted=0)
assert r['Data.write']['observed_union_us']==80000 and r['GPU.backboardd.submit']['records']==1
hit=w['largest_overlaps']['IPC.Preferences']
assert hit['complete'] and hit['peer_pid']==49
s=hit['stack']
assert s['pc_text']['offset_hex']=='0x0' and s['lr_text']['offset_hex']=='0x4'
assert s['frames_text'][2] is None and s['pc_text']['image']=='fixture.dylib'
assert report['max_metal_callback_after_return_us']==2160000
assert report['events']['lost_waits']==2 and report['events']['metal_clock_or_identity_mismatch']==1
hist=report['retirement_histogram']
assert hist['snapshot']==17 and hist['partial_snapshots']==hist['invalid']==1
assert hist['categories']['includes_move']['p95_range_us']==[16667,33000]
assert hist['categories']['includes_move']['p50_range_us']==[0,16666]
assert api['bounds'](dict(n=1,bins=[0]*7+[1],peak_us=5500001),95)==[5000000,5500001]
assert api['bounds'](dict(n=0),95) is None
w=feed([pending,edge,stack])['windows'][0]
assert w['pending'] and w['elapsed_us']==200000
assert not w['largest_overlaps']['IPC.Preferences']['complete']
assert feed([complete,pending])['windows'][0]['pending'] is False
r=feed([complete,edge,b'QCOM USB LOSS overflow=0 contention=330 transport=0',stack])
assert 'stack' not in r['windows'][0]['largest_overlaps']['IPC.Preferences']
assert r['events']['stack_without_matching_edge']==1
assert feed([event(pending),event(complete,2)])['windows']==[]
assert feed([complete.replace(b'age_us=1100000',b'age_us=100'),pending.replace(b'hid=4',b'hid=0')])['windows']==[]
many=[f'PLR gap v1 f={i} hid={i} kind=3 phase=1 input_us={i+400} retire_us=400 gap_us={100000+2*i} age_us={100000+i}'.encode() for i in range(1,1001)]
r=feed(many)
assert len(r['windows'])==api['WINDOWS'] and r['windows'][0]['hid']==1000
assert r['windows'][-1]['hid']==1001-api['WINDOWS']
print('PASS selected HID intervals, delayed Metal events, concurrent wait union, stack offsets, mixed user and kernel records')

rng=random.Random(0x6A1)
for i in range(80):
    points=set()
    seg=Segments()
    for j in range(40):
        a,b=sorted(rng.sample(range(300),2))
        seg.add(a,b)
        points.update(range(a,b))
        assert seg.report()['observed_union_us']==len(points)
seg=Segments()
for j in range(2048):
    seg.add(4*j,4*j+1)
assert seg.report()['omitted']==2048-api['RANGE_LIMIT']
seg.add(0,8192)
assert seg.report()['observed_union_us']==8192
print('PASS 3200 interval updates, out of order, limits, containment, adjacency and overlap')

wire=b'\r\n'.join(lines)+b'\r\n'
raw=b'partial-header\n'+wire+complete
ev=[]
a=api['read_interval'](io.BytesIO(raw),5,len(raw),ev.append)
assert ev==lines and a==hashlib.sha256(raw[5:]).hexdigest()
try:api['read_interval'](io.BytesIO(raw),0,len(raw)+1,ev.append)
except ValueError: pass
else:raise AssertionError('short read accepted')
with tempfile.TemporaryDirectory() as tmp:
    d=Path(tmp)
    (d/'SIMULATION.txt').write_text('In-memory metadata fixture. Never report as a device.')
    f=d/'xnu.log'
    f.write_bytes(wire)
    (d/'live.log').write_bytes(b'X'*len(wire))
    (d/'xnu-rx.jsonl').write_bytes(b'X'*len(wire))
    snap=dict(image_expected='b'*64,state='fixture',warnings=[],bytes_indexed=len(wire))
    meta=dict(privacy=session['LOCAL_PROFILE'],redacted_lines=0,sha256=hashlib.sha256(wire).hexdigest())
    def audit(token,consume):
        assert token==d.name
        for line in lines:consume(line)
        return dict(image_sha256='b'*64)
    with patch.dict(ui,monitor=lambda *_:snap),patch.dict(session,metadata=lambda *_:meta,audit=audit):
        live=api['read_capture'](d,True)
        done=api['read_capture'](d,False)
        assert live['disk']['size_ratio']==3 and live['provisional'] and not live['verified_receipt']
        assert not done['provisional'] and done['windows']==live['windows']
        assert done['observed_file_sha256']==meta['sha256'] and done['verified_receipt']
        f.write_bytes(b'#'+wire[1:])
        try: api['read_capture'](d,False)
        except session['Invalid']: pass
        else: raise AssertionError('mismatch accepted')
        meta['redacted_lines']=1
        try: api['read_capture'](d,True)
        except session['Invalid']: pass
        else: raise AssertionError('wrong profile accepted')
print('PASS bounded live prefix, truncated ends, private sidecar sizes, changed input and profile rejection')

# Run the actual patched kernel emitter in its C fixture; use the two spans
# from test-ui-wait.c. The second one begins in an idle period.
actual = runpy.run_path(str(Path(__file__).with_name('test-ui-wait.py')))['raw']
items = actual.splitlines() + [
    b'PLR gap v1 f=20 hid=77 kind=3 phase=1 input_us=5000000 retire_us=4880000 gap_us=320000 age_us=200000',
    b'PLR gap v1 f=21 hid=77 kind=1 phase=1 input_us=5000000 retire_us=9600000 gap_us=4720000 age_us=4600000',
    b'PLR gap v1 f=40 hid=84 kind=3 phase=1 input_us=11060000 retire_us=11030000 gap_us=4330000 age_us=4300000']
real=feed(items)
assert len(real['windows'])==2
a,b=real['windows']
assert not a['pending'] and b['pending']
ipc=a['largest_overlaps']['IPC.SpringBoard']
assert ipc['tid']==791 and ipc['peer_pid']==88 and ipc['phase']==2 and ipc['complete']
assert ipc['overlap_us']==4500000 and a['intervals']['any_sample']['observed_union_us']==4500000
assert len(ipc['stack']['addresses'])==2
ipc=b['largest_overlaps']['IPC.Preferences']
assert ipc['tid']==792 and not ipc['complete'] and not ipc['stack']['addresses']
assert 4200000<=ipc['overlap_us']<=4300000 and ipc['peer_pid'] is None
assert real['events']['lost_waits']==2
print('PASS compiled kernel emitter: pending to 4.5 s reply, peer PID, missing return, idle at entry, and dropped samples')
