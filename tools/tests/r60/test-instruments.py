#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Typed metric views must not change the local byte stream or invent evidence."""
from pathlib import Path
import io
import json
import runpy
import sys

if not __debug__: raise SystemExit('enable assertions')
root=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(root/'work/full74'))
import plrlogprivacy as wire
import plrui

Diagnostics=runpy.run_path(str(root/'tools/check-plr-ui.py'))['Diagnostics']
graphic=b'PLR graphic v1 sample=0 kind=2 scale=3 placeholder=0 w=87 h=87 alpha=7569 opaque=237 span=201 rc=0'
lcs=b'PLR LCS v2 sample=2 item=1 ms=123456 end=123499 bid=2 url=12 child=4 urlchild=12 uuid=21 src=4 have=31 same=1 reuse=12 err=2'
assert wire.ui_metric(graphic)[1]['w']==87 and wire.ui_metric(lcs)[1]['uuid']==21
for src,old,reject in [
    (graphic,b'alpha=7569',b'alpha=7570'),(graphic,b'placeholder=0',b'placeholder=3'),
    (graphic,b'scale=3',b'scale=1'),(graphic,b'rc=0',b'rc=7'),
    (graphic,b'opaque=237',b'opaque=1'),(lcs,b'reuse=12',b'reuse=13'),
    (lcs,b'uuid=21',b'uuid=22'),(lcs,b'end=123499',b'end=123455'),(lcs,b'src=4',b'src=04')]:
    assert old in src and wire.ui_metric(src.replace(old,reject)) is None, reject
legacy=b'FXLOG 124.000 ace6t-touch-state[70] '
fake=b'FXLOG 124.001 SpringBoard[88] '
for row in (graphic,lcs):
    frame=legacy+row+b'\n'
    f=wire.Filter()
    assert f.push(frame)+f.finish()==frame
    g=wire.Filter()
    assert g.push(fake+row+b'\n')+g.finish()!=fake+row+b'\n'
sink=io.StringIO()
d=Diagnostics(sink)
raw=[]
for n,row in enumerate((lcs,graphic),1):
    d.feed(row)
    d.feed(legacy+row)
    d.feed(fake+row)
    for name in ['ace6t-touch-state','SpringBoard']:
        frame=b'FXUI v2 us=12 src=%d pid=76 n=%d type=400 mt=2 tid=3 lv=0 i=0 end=1 z=%02x '%(
            wire.UI_NAMES.index(name)+1,n,len(row))+row
        raw.append(frame)
        d.feed(frame)
d.feed(fake+b'PLR dhcpparent v1 stage=2 rc=0')
summary=d.summary()
assert len(summary['settings_graphics'])==len(summary['launch_detail'])==3
assert 'PLR dhcpparent v1' not in summary['last']
assert [json.loads(t)['text'] for t in sink.getvalue().splitlines()]==[t.decode() for t in (lcs,lcs,graphic,graphic)]
a=b'PLR audio v1 phase=1 apm=0 rpc=7 heap=7 pool4m=0 wait_ms=0 polls=0 rc=36 assign=0 audio_dma=0 play=0'
b=b'PLR audio v1 phase=2 apm=0 rpc=5 heap=7 pool4m=0 wait_ms=30 polls=7 rc=45 assign=0 audio_dma=0 play=0'
c=b'PLR audio v1 phase=2 apm=60 rpc=6 heap=3 pool4m=0 wait_ms=0 polls=0 rc=60 assign=0 audio_dma=0 play=0'
for record,state in [(a,'pending'),(b,'channel_up'),(c,'apm_failed')]:
    d.feed(record)
    out=d.health.device.report()['audio']
    assert out['rpc_status']==state and out['playback']=='unverified'
assert not wire.ui_metric(b.replace(b'play=0',b'play=1'))
assert not wire.ui_metric(c.replace(b'rc=60',b'rc=1'))
raw.extend([a,b,c,fake+lcs,b'FXLOG 123.111 CommCenter[20] QMI 0x002f synthetic error raw',graphic+b' X'])
local=b'\n'.join(raw)+b'\n'
f=wire.Filter(local_ui=True)
assert b''.join(f.push(local[i:i+7]) for i in range(0,len(local),7))+f.finish()==local
print('PASS LCS v2 and Settings caps, origin attribution, raw local content and audio boundaries')

def event(serial=1,typ=0x400,formatted=True):
    return f'FXUI v2 us=1 src=2 pid=76 n={serial} type={typ:x} mt=7 tid=1 lv=0 i=0 end={1 if formatted else 2} z=00 '.encode()
def heartbeat(t,n):
    return f'PLR uistream v1 us={t} callbacks={n} errors=0 missing=0 last_us={t}'.encode()
def statistics(t,n,src):
    return f'PLR uistat v2 us={t} src={src} input={n} miss=0 queued={n} attempts={n} sent={n} format_us=1 peak_us=1'.encode()
def slot(n):
    return f'PLR uilag v1 ms=54500 touch=54000 slot={n} fg=1 pre=0 span=500 n=10 cpu=1 cs=1 run=1 queue=1 wait=1 hint=1 age=1 rq=1 gap=1'.encode()

opening=b'FXLOG local stream open all=1 labels=42 flags=120 log=1 trace=1 objc=1 monitor=1'
def view(*rows):
    d=Diagnostics()
    for row in rows: d.feed(row)
    out=d.summary()['health']
    assert d.summary()['health']==out
    return out
all_stats=[statistics(10,int(i==2),i) for i in range(1,len(plrui.NAMES)+1)]
normal=[opening,event(),heartbeat(10,1),*all_stats]
assert not view(*normal)['warnings']
assert 'system_stream_loss' in view(opening,event(typ=0x700))['warnings']
assert 'format_unavailable' in view(opening,event(formatted=False))['warnings']
lost=view(opening,event(),heartbeat(1,1),event(2),heartbeat(80000001,2))
assert {'source_stats_stale','source_stats_incomplete'}<=set(lost['warnings'])
r=view(*normal[:-1])
assert r['last_closed_report_missing']==['other'] and r['incomplete_source_reports']==1
duplicate=view(opening,event(),event(),heartbeat(9,2),statistics(9,2,2))
assert {'sequence_regression','message_count_gap'}<=set(duplicate['warnings'])
assert duplicate['by_source_at_last_report']['SpringBoard']['missing_at_report']==1
r=view(*normal,b'PLR exec 42 Preferences',opening,event(),*[slot(i) for i in [0,2,3,4,5]])
assert r['missing_after_touch']==['Preferences'] and r['preferences_observed']
r=view(*normal,b'PLR exec 42 Preferences',b'PLR exit request 42 Preferences wait-status=5',
       opening,event(),*[slot(i) for i in [0,2,3,4,5]])
assert not r['preferences_observed'] and r['missing_after_touch']==[]
reset=view(opening,event(),event(2),heartbeat(10,2),event(),heartbeat(20,1),statistics(20,1,2))
assert reset['current_epoch_uncertain'] and 'stream_epoch_uncertain' in reset['warnings']
assert not reset['by_source_at_last_report']['SpringBoard']['missing_at_report']
print('PASS all-source heartbeat, partial close, duplicates, loss events, relaunch and unknown epoch')

h=plrui.Health()
for line in [b'PLR peers v1 sample=0 ref=0 adsp=0 aitems=31 wpss=0 witems=12',
             b'PLR radio v2 sample=0 auth=0 ready=0 port_errno=50',
             b'PLR MPSS v1 sample=0 result=6 items=12 state=0 restart=0']:
    h.feed(line)
r=h.report()['device_observations']['radio']
assert r['peers']['matched_latest'] and r['latest_smem']['description']=='no_inbound'
assert r['communication']=='unverified'
h.feed(b'PLR peers v1 sample=1 ref=8 adsp=0 aitems=31 wpss=0 witems=31')
h.feed(b'PLR radio v2 sample=1 auth=0 ready=0 port_errno=50')
h.feed(b'PLR MPSS v1 sample=1 result=6 items=12 state=0 restart=0')
peers=h.report()['device_observations']['radio']['peers']
assert not peers['matched_latest'] and peers['changes']=={'wpss':1}
assert not wire.ui_metric(b'PLR peers v1 sample=1 ref=8 adsp=1 aitems=3 wpss=0 witems=31')
for cap in (16384,1048576):
    busy=f'PLR usbq v1 pending={cap-1} peak={cap} capacity={cap}'.encode()
    h.feed(b'FXLOG 12.000 SpringBoard[1] '+busy)
    assert 'usb_backlog' not in h.report()['warnings']
    h.feed(busy)
    assert 'usb_backlog' in h.report()['warnings']
    h.feed(f'PLR usbq v1 pending={cap//4+1} peak={cap} capacity={cap}'.encode())
    assert 'usb_backlog' in h.report()['warnings']
    h.feed(f'PLR usbq v1 pending={cap//4} peak={cap} capacity={cap}'.encode())
    assert 'usb_backlog' not in h.report()['warnings']
assert not wire.ui_metric(b'PLR usbq v1 pending=33 peak=32 capacity=16384')
assert h.report()['usb_peak_by_capacity']=={'16384':16384,'1048576':1048576}
assert h.report()['usb_queue_reports']==6
print('PASS control-peer comparison, old sample mismatch, queue pressure, recovery and invalid counters')
