#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Synthetic timing, boundaries and cross-record correlation. No device access."""
import contextlib
import io
import json
from pathlib import Path
import runpy
import sys

ROOT = Path(__file__).resolve().parents[3]
API = runpy.run_path(str(ROOT/'tools/check-plr-swipe.py'))
PRIVACY = runpy.run_path(str(ROOT/'work/full74/plrlogprivacy.py'))
Accumulator = API['SwipeAccumulator']
SECRET = b'UNPRINTABLE_SYNTHETIC_MARKER'


def swipe(n, f, hid, phase, contact, valid, start, post, retire, mode):
    return (b'PLR swipe v1 n=%d f=%d hid=%d phase=%d hid_us=%d valid_us=%d '
            b'start_us=%d post_us=%d retire_us=%d mode=%d' %
            (n,f,hid,phase,contact,valid,start,post,retire,mode))


def gpu(start, hid=1, stage=3, role=1, rc=0):
    return (b'PLR gpuwait v1 role=%d stage=%d client=1 hid=%d us=%d gate_us=50 '
            b'call_us=100 fence=0 rc=%x why=1' % (role,stage,hid,start,rc))


def stat(sample, kind, bins, peak):
    return (b'PLR gapstat v1 sample=%d kind=%d total=%d lt17=%d lt34=%d lt50=%d lt100=%d '
            b'lt500=%d lt1000=%d lt5000=%d ge5000=%d peak_us=%d' %
            (sample,kind,sum(bins),*bins,peak))


def gap(f, hid, kind, phase, contact, retire, interval, age):
    return (b'PLR gap v1 f=%d hid=%d kind=%d phase=%d input_us=%d retire_us=%d gap_us=%d age_us=%d' %
            (f,hid,kind,phase,contact,retire,interval,age))


def privacy():
    u = 2**32-1
    t = 2**64-1
    markers = [
        swipe(u,u,u,3,t,t,t,t,t,3),
        gpu(t,hid=u,rc=u),
        gap(u,u,3,3,t,t,t,t),
        stat(u,2,[0]*7+[u],t),
        b'PLR wlan v1 kind=3 code=255 err=255 n=4294967295',
        b'PLR wlan v2 sample=64 daemon=1 opens=4294967295 req=4294967295 scans=4294967295 '
        b'reads=4294967295 joins=4294967295 events=4294967295 errors=4294967295',
        (b'PLR present v1 n=%u result=%u path=%u gap_us=%u prepare_us=%u import_us=%u build_us=%u '
         b'submit_us=%u release_us=%u check_us=%u store_us=%u finish_us=%u total_us=%u checked=%u' %
         (u,u,9,u,*([99999999]*8),u,1)),
    ]
    for local in (True,False):
        for line in markers:
            assert len(line)+1 <= 255 and PRIVACY['ui_metric'](line)
            raw = line+b'\n'
            for cut in range(len(raw)+1):
                filt = PRIVACY['Filter'](local_ui=local)
                assert filt.push(raw[:cut])+filt.push(raw[cut:])+filt.finish()==raw
            assert not PRIVACY['ui_metric'](line+b' '+SECRET)
            filt = PRIVACY['Filter'](local_ui=local)
            injected=line+b' '+SECRET+b'\n'
            received=filt.push(injected)+filt.finish()
            if local: assert received==injected  # Raw local capture, decoder rejects malformed metrics.
            else: assert SECRET not in received
    assert not PRIVACY['ui_metric'](swipe(1,1,1,2,1,2,3,4,t+1,0))
    assert not PRIVACY['ui_metric'](gap(1,1,4,2,1,2,3,4))


def timing():
    acc = Accumulator()
    first = swipe(1,1,1,1,1000,2000,2500,8500,9000,0)
    rows = [gpu(1200), gpu(1400), gpu(900), gpu(1980), gpu(1190,role=2), gpu(1400,stage=4),
            gpu(1100,rc=0xe00002c7), first, first[:-1]+b'1',
            swipe(2,2,2,2,11000,12000,12500,18000,19000,1),
            swipe(3,3,2,2,11000,24000,24500,49000,50000,2),
            swipe(4,4,3,3,52100,53000,53500,58500,61000,3),
            swipe(6,5,4,1,62000,66000,67000,69000,71000,3),
            swipe(8,7,5,2,72000,75000,76000,77000,79000,0)]
    other = Accumulator()
    for line in rows:
        acc.feed(line+b'\r\n')
        other.add(*PRIVACY['ui_metric'](line))
    out = acc.summary()
    assert out == other.summary() == acc.summary()
    assert out['sampled']['unique']==6 and out['sampled']['repeated']==1
    assert out['sampled']['discontinuities']==2 and out['slow']['segments']==1
    assert out['us']['hid_to_valid']['n']==5 and out['us']['hid_to_valid']['p50']==1000
    assert out['submit_candidates']['matched']==1 and out['submit_candidates']['ambiguous']==1
    assert out['us']['hid_to_gpu_start']['max']==400 and out['us']['gpu_end_to_valid']['min']==450
    assert out['us']['retire_interval']['n']==3 and out['us']['continuous_move_retire_interval']['n']==1
    assert out['us']['continuous_move_retire_interval']['min']==10000
    assert not out['causal_pairing'] and not out['panel_scanout_measured']
    acc.feed(swipe(9,8,6,1,80000,79000,81500,83000,84000,1))
    acc.feed(swipe(9,8,6,1,80000,81000,81500,83000,84000,1))
    acc.feed(b'PLR swipe v1 '+SECRET)
    acc.feed(b'FXUI v1 '+first)
    acc.feed(first.replace(b"retire_us=9000",b"retire_us=8900"))
    fixed = acc.summary()
    assert fixed['sampled']['invalid']==2 and fixed['sampled']['out_of_order']==1
    assert fixed['us']['retire_interval']['n']==3 and SECRET.decode() not in json.dumps(fixed)


def long_stalls():
    acc = Accumulator()
    for line in [swipe(1,1,0,0,0,980000,981000,999000,1000000,1),
                 swipe(2,2,1,1,1050000,2190000,2191000,2199000,2200000,2),
                 swipe(3,3,450,2,6650000,6690000,6691000,6699000,6700000,2),
                 gap(1,1,3,1,1050000,1000000,150000,100000),
                 gap(1,1,3,1,1050000,1000000,1150000,1100000),
                 gap(2,1,1,1,1050000,2200000,1200000,1150000),
                 gap(3,3,2,1,2300000,6700000,4500000,4400000),
                 gap(4,0,0,0,0,12700000,6000000,0),
                 gap(4,0,0,0,1,12700000,6000000,0),
                 stat(1,0,[0]*7+[1],6000000), stat(1,1,[0]*6+[1,0],1200000),
                 stat(1,2,[0]*6+[1,0],4500000),
                 stat(2,0,[1]+[0]*6+[1],6000000),stat(2,1,[0]*8,0),stat(2,2,[0]*7+[2],50000)]:
        acc.feed(line)
    result = acc.summary()
    assert result['slow']['observed']==2 and result['slow']['longest_frames']==2
    assert result['us']['hid_to_retire']['max']==1150000
    gaps = result['retire_gaps']
    assert gaps['cumulative']['snapshot']==1 and gaps['cumulative']['invalid']==2
    assert gaps['cumulative']['partial_snapshots']==1
    assert gaps['cumulative']['categories']['includes_move']['ge_1s']==1
    assert gaps['sparse']['pending_episodes']==1 and gaps['sparse']['invalid']==1
    assert gaps['sparse']['input_to_retire_us']['includes_move']['max']==4400000
    assert gaps['sparse']['pending_age_lower_bound_us']['n']==2
    assert gaps['sparse']['interval_us']['no_input']['max']==6000000


if __name__ == '__main__':
    if not __debug__ or sys.argv[1:] not in ([], ['--local']):
        raise SystemExit('run without -O, optional --local')
    privacy()
    timing()
    long_stalls()
    captured = io.StringIO()
    with contextlib.redirect_stdout(captured):
        assert API['main'](['--'+SECRET.decode()])==2
    assert SECRET.decode() not in captured.getvalue()
    print('PASS sparse timing, ordered joins, 1.2s/4.5s stalls, pending, complete snapshots and privacy splits')
    if '--local' in sys.argv:
        captured = io.StringIO()
        with contextlib.redirect_stdout(captured):
            assert API['main'](['9cd56ad020ba9e18'])==0
        assert json.loads(captured.getvalue())['swipe']['sampled']['unique']==0
        print('PASS archived R59 has no R60 swipe records')
