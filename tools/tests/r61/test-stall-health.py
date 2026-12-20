#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Synthetic clocks, stalled streams and repeated polls. No capture files or device."""
import io
import json
from pathlib import Path
import runpy

if not __debug__:
    raise SystemExit('assertions required')
ROOT = Path(__file__).resolve().parents[3]
UI = runpy.run_path(str(ROOT / 'tools/check-plr-ui.py'))
Diagnostics = UI['Diagnostics']
OPEN = b'FXLOG local stream open all=1 labels=42 flags=120 log=1 trace=1 objc=1 monitor=1'
START = b'PLR fswatch v1 us=1 active=1'
BEGIN = b'PLR fsbegin v1 n=1 us=5000001'
END = b'PLR fsstat v1 n=1 us=5000001 took_us=100000000 reason=0 error=0 size=4096 blocks=524288 free=300000 avail=250000'
RX = 900000000000000
RAM = b'PLR ramwatch v1 n=1 us=300000000 ok=1 usedKiB=65536 poolKiB=262144 rd=8 wr=10 full=0 alloc=0 short=0'
LAG = (b'PLR uilag v1 ms=300000 touch=300000 slot=0 fg=1 pre=0 span=500 n=3 '
       b'cpu=18 cs=4 run=1 queue=2 wait=3 hint=0 age=12 rq=19 gap=3')
SWIPE = (b'PLR swipe v1 n=1 f=1 hid=4 phase=1 hid_us=299000000 valid_us=299990000 '
         b'start_us=299991000 post_us=299999999 retire_us=300000000 mode=0')


def stream(start=True):
    d = Diagnostics(io.StringIO())
    rows = [OPEN, START]
    if start:
        rows.append(BEGIN)
    rows += [b'FXUI v2 us=10000000 src=2 pid=76 n=1 type=400 mt=74cbb1 tid=6 lv=0 i=0 end=1 z=02 ok',
             b'PLR uistream v1 us=11000000 callbacks=1 errors=0 missing=0 last_us=10000000']
    for i in range(1, 44):
        n = int(i == 2)
        rows.append((f'PLR uistat v2 us=11000000 src={i} input={n} miss=0 queued={n} attempts={n} '
                     f'sent={n} format_us=0 peak_us=0').encode())
    for number, line in enumerate(rows, 1):
        d.primary_row(number, line, RX)
    return d


def gap(age, pending=True, at=10000000, hid=2):
    retire = at-1000000 if pending else at+age
    return (f'PLR gap v1 f={50 if pending else 51} hid={hid} kind={3 if pending else 1} phase=1 '
            f'input_us={at} retire_us={retire} gap_us={1000000+age} age_us={age}').encode()


def clocks():
    h = stream(False).summary()['health']
    assert 'data_space_not_started' in h['warnings']
    assert not h['device_observations']['data_space']['has_valid_sample_in_epoch']
    for record in [RAM, LAG, SWIPE, gap(290000000), gap(290000000, False)]:
        d = stream()
        d.primary_row(55, record, RX)
        h = d.summary()['health']
        assert {'heartbeat_stale', 'data_space_pending'} <= set(h['warnings']), (record, h['warnings'])
        assert h['host_heartbeat_age_s'] == 0 and h['device_us_since_heartbeat'] == 289000000
        assert h['device_observations']['data_space']['last_record_age_us'] == 294999999
    d = stream()
    d.primary_row(55, END, RX)
    h = d.summary()['health']
    s = h['device_observations']['data_space']
    assert h['device_us_since_heartbeat'] == 94000001 and s['has_valid_sample_in_epoch']
    assert 'heartbeat_stale' in h['warnings'] and 'data_space_pending' not in h['warnings']
    d.primary_row(56, OPEN, RX)
    assert not d.summary()['health']['device_observations']['data_space']['has_valid_sample_in_epoch']
    d = stream()
    # No device time advance. Only a receiving host can date this silence.
    for i, line in enumerate([b'FXLOG 9.000 Preferences[1] '+RAM,
                              RAM.replace(b'n=1 ',b'n=0 '),
                              gap(290000000).replace(b'gap_us=291000000', b'gap_us=0'),
                              b'PLR uiipc v1 ms=11000 touch=0 slot=0 pre=0 span=30 sync=0 reply=0 '
                              b'block=0 err=0 us=300000000 peak=0 hold=0 lost=0']):
        d.primary_row(60+i, line, RX+75*10**9)
    assert not d.summary()['health']['warnings']
    d.primary_row(70, b'unrelated', RX+76*10**9)
    h = d.summary()['health']
    assert h['host_heartbeat_age_s'] == h['host_fxui_gap_s'] == 76
    assert h['warnings'] == ['fxui_stale','heartbeat_stale']
    # A fresh timer without new callbacks cannot clear the data gap.
    silent = stream()
    silent.primary_row(70, b'PLR uistream v1 us=87000000 callbacks=1 errors=0 missing=0 last_us=10000000', RX+76*10**9)
    alerts=silent.summary()['health']['warnings']
    assert {'fxui_stale','messages_stalled','callbacks_stalled'} <= set(alerts) and 'heartbeat_stale' not in alerts
    assert h['device_us_since_heartbeat'] == 0 and h['device_observations']['data_space']['pending']
    assert json.loads(d.out.getvalue())['text'] == 'ok'
    assert d.summary()['health'] == h
    print('PASS independent RX and uptime clocks, five progress sources, first job, completion and restart')


def windows():
    d = Diagnostics()
    d.context(10000000, 10100000, 'early')
    d.feed(gap(30000000))
    d.context(40200000, 40250000, 'halo')
    d.context(41000000, 41100000, 'later')
    d.feed(gap(60000000))
    for i in range(2100):
        d.context(44000000+i, 45000000+i, 'many')
    for i in range(3, 18):
        d.feed(gap(30000000*i))
    d.feed(gap(510000000, False))
    d.feed(gap(30000000))
    d.feed(gap(520000000))
    d.feed(gap(4500000, False, at=522000000, hid=3))
    d.feed(gap(1200000, at=530000000))
    d.feed(gap(1100000, at=530000000))
    w = d.summary()['input_windows']
    assert len(w) == 3 and [r['input_age_us'] for r in w] == [510000000,4500000,1200000]
    assert w[0]['pending_max_age_us'] == 510000000 and not w[0]['pending']
    assert w[0]['frame'] == 51 and w[2]['pending'] and w[2]['hid'] == w[0]['hid']
    assert w[0]['nearby'] == {'early':1, 'halo':1, 'later':1, 'many':2100}
    d = Diagnostics()
    for i in range(1, 201):
        d.feed(gap(100000+i, at=10000000+i*3000000, hid=i))
    w = d.summary()['input_windows']
    assert len(w) == 16 and [r['hid'] for r in w] == list(range(200,184,-1))
    print('PASS one window per HID and input time, equal-time close, late polls, context ring wrap and top 16')


if __name__ == '__main__':
    clocks()
    windows()
