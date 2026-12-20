#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Regression fixtures for check-plr-bus.py. No device or image access."""
from pathlib import Path
import runpy

if not __debug__:
    raise SystemExit('assertions required')
parse = runpy.run_path(str(Path(__file__).resolve().parents[2]/'check-plr-bus.py'))['summarize']
start = 'PLR exec 17 backboardd\n'
stop = 'PLR exit request 17 backboardd wait-status=8a\n'
stack = ('PLR backboardd pid=17 sig=10 base=100000000 cacheSlide=1000\n'
         '  PC 20cf93114 18478d1a8\n')
marker = 'PLR backboardd BUS n=1 pid=17 pc=20cf93114 cacheSlide=1000\n'
bad = ('PLR BB fault n=1 pid=17 pc=20cf93114 cacheSlide=1000 esr=92000061 code=101 '
       'map=1 prot=3 attr=0 off=7fc1 size=10000 span=8001 room=8000 pair=1 mod16=1\n')
shape = ('PLR surface bounds ok=1 n=1 w=1290 h=2796 stride=5376 alloc=15031296 '
         'length=15036416 format=42475241 planes=0\n')
assert 5376*2796 == 15031296
r = parse(start + stop + stack + stack + stop.replace('17', '19') + marker)
assert r['sigbus_exits'] == 2 and r['samples_by_source'] == {'exit': 1, 'missing': 1}
assert r['pc_minus_slide_samples'] == {'0x20cf92114': 1}
assert parse(start + marker + stop)['samples_by_source'] == {'missing': 1}
r = parse(start + bad + stop + marker + stack)
assert r['samples_by_source'] == {'fault': 1} and not r['exits'][0]['exit_disagrees']
event = r['exits'][0]['preceding_faults'][0]
assert event['observations'] == ['alignment', 'device_nGnRnE', 'bzero_tail_far_matches',
                                 'tail_unaligned_16', 'crosses_start_entry']
assert event['span'] == 32769 and event['room'] == 32768
normal = bad.replace('attr=0', 'attr=44').replace('room=8000', 'room=10000')
r = parse(start + normal + stop + marker.replace('3114', '3118'))
assert r['exits'][0]['exit_disagrees']
assert 'within_start_entry' in r['exits'][0]['preceding_faults'][0]['observations']
assert 'normal_nc' in r['exits'][0]['preceding_faults'][0]['observations']
r = parse(start + bad + normal.replace('3114', '3118') + stop)
assert r['samples_by_source'] == {'ambiguous': 1} and not r['pc_minus_slide_samples']
for seq in (start + bad + start + stop,
            start + bad + stop.replace('8a', 'f') + stop,
            start + bad.replace('pid=17', 'pid=18') + stop):
    r = parse(seq)
    assert r['unpaired_faults'] == 1 and r['samples_by_source'] == {'missing': 1}
r = parse(start + bad.replace('pair=1', 'pair=0') + stop)
assert 'crosses_start_entry' not in r['exits'][0]['preceding_faults'][0]['observations']
r = parse(start + bad[:95] + '\n' + bad.replace('9200', '1200') + stop)
assert r['malformed_lines'] == 2 and r['samples_by_source'] == {'missing': 1}
assert parse(shape)['surface_samples'][0]['matches_gate']
broken = shape.replace('ok=1', 'ok=0').replace('1290', '1291').replace('2796', '2797').replace(
    '5376', '5375').replace('length=15036416', 'length=1000')
r = parse(broken)['surface_samples'][0]
assert r['matches_gate'] and r['issues'] == [
    'width', 'height', 'stride', 'short_allocation', 'short_descriptor']
assert not parse(broken.replace('ok=0', 'ok=1'))['surface_samples'][0]['matches_gate']
print('R58 backboardd fault and surface diagnostic fixtures passed')
