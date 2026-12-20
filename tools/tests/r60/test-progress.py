#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise live derived observations. All original bytes stay in xnu.log."""
import sys
from pathlib import Path
import json
import hashlib

root=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(root/'work/full74'))
import plrui
if not __debug__ or sys.argv[1:] not in ([],['--local']): raise SystemExit('use [-B] test-progress.py [--local]')
h=plrui.Health()
marker=b'PLR exit request 123 SpringBoard wait-status=5'
for text in (marker,b'PLR exec 13 CommCenter',b'PLR radio v2 sample=0 auth=0 ready=0 port_errno=50',
             b'obj_checksum_verify:6815: disk3s1 failed: cksum 0x0'):
    h.feed(b'FXLOG 3.000 SpringBoard[4] '+text)
    h.feed(b'FXUI v2 us=123 src=1 pid=12 n=1 type=400 mt=1 tid=1 lv=0 i=0 end=1 z=%02x '%len(text)+text)
assert plrui.Health().device.report()==h.device.report()
for s in [b'PLR radio v2 sample=0 auth=0 ready=0 port_errno=50',
          b'PLR MPSS v1 sample=0 result=6 items=12 state=0 restart=0',b'PLR exec 17 CommCenter',
          b'PLR radio v3 sample=10 elapsed_s=90 changed=1 auth=0 ready=0 port_errno=50']:
    h.feed(s)
r=h.device.report()['radio']
assert not r['matched_latest'] and r['latest_smem']['state'] is None and r['after_commcenter_exec']==0
h.feed(b'PLR MPSS v2 sample=10 elapsed_s=90 changed=1 result=0 items=31 state=143 restart=1')
r=h.device.report()['radio']
assert r['matched_latest'] and r['after_commcenter_exec']==r['late_samples']==1
assert r['last_valid_smem']['fatal'] and r['last_valid_smem']['ready_bit']
assert r['communication']=='unverified'
h.feed(b'PLR MPSS v2 sample=11 elapsed_s=120 changed=0 result=0 items=12 state=2 restart=0')
h.feed(b'PLR radio v3 sample=12 elapsed_s=121 changed=0 auth=0 ready=1 port_errno=0')
h.feed(b'PLR radio v2 sample=99 auth=0 ready=0 port_errno=50')
assert h.device.report()['radio']==r and sum(h.device.issues.values())==3
for row in [
    b'PLR wlan v2 sample=12 daemon=1 opens=1 req=4 scans=1 reads=6 joins=0 events=1 errors=2',
    b'PLR wlan v3 sample=12 short=1 prefix=0 stale=1 busy=1',
    b'PLR dhcpparent v1 stage=3 rc=0',
    b'FXLOG 1760000000.000 ace6t-wifi-dhcp[5] station=en0 config=0 link=0 ipv4=0 lease=-1',
    b'PLR gpu v1 role=1 stage=3 ok=256 fail=0 timeout=0 rc=0 lost=0',
    b'PLR gapstat v1 sample=1 kind=2 total=5 lt17=1 lt34=1 lt50=1 lt100=0 lt500=1 lt1000=0 lt5000=1 ge5000=0 peak_us=1510000',
    b'PLR ramdisk v1 cause=3 usedKiB=1048576 capKiB=1048576 poolKiB=1048576 freePages=0 trim=55 reclaimed=35 zero=4 full=1 alloc=0 short=1',
    b'PLR ramfirst v1 us=123 n=4 cause=3 write=1 block=255 blocks=16 usedKiB=1048576 poolKiB=1048576 freePages=0',
    b'PLR ramfirst v1 us=124 n=4 cause=3 write=1 block=256 blocks=16 usedKiB=1048576 poolKiB=1048576 freePages=0',
    b'obj_checksum_verify:6815: disk3s1 failed: cksum 0x0',marker,marker]:
    h.feed(row)
res=h.report()
d=res['device_observations']
assert d['display']['last_per_client']['1.submit']['ok']==256
assert d['display']['retirement_intervals']['motion']['total']==5
assert d['ram']['last']['full']==1 and d['ram']['first_faults']['3']['block']==255
assert d['wifi']['station']['link']==0 and d['wifi']['copyout']['stale']==1
assert d['wifi']['requests']['reads']==6 and d['wifi']['dhcp_parent']['stage']==3
assert {'repeated_springboard_sigtrap','data_checksum_failure_observed','ram_io_failure_observed'}<=set(res['warnings'])
assert json.loads(json.dumps(res))==res
print('PASS typed live diagnostics, partial modem pairs, stale bits, raw outer events and count snapshots')

def replay(path,digest):
    state=plrui.Health()
    raw=path.read_bytes()
    assert hashlib.sha256(raw).hexdigest()==digest
    for row in raw.split(b'\n'): state.feed(row.rstrip(b'\r'))
    return state.report()['device_observations']

if sys.argv[1:]:
    p=replay(root/'work/full74/out/9cd56ad020ba9e18/xnu.log','d026bc5299d8087e0098371a4a8c369b9e6f520114c8f08102247429555cffcb')
    c=replay(root/'work/r59-scratch/device-9cd56ad020ba9e18/late-cdc-20261220-060840/xnu.log',
             'ef3d8486cc0c40339fcf83fa065659fbd5c35d1d3423014d8fe3da6e41d0da8f')
    assert p['radio']['matched_latest'] and p['radio']['outcomes']=={'no_inbound':10}
    assert not p['radio']['after_commcenter_exec'] and p['starts']['CommCenter']==1
    assert p['exit_signals']['SpringBoard.6']==1 and p['exit_signals']['cameracaptured.11']==19
    assert p['wifi']['scan']=={'count':48,'status':0} and p['wifi']['station']['ipv4']==0
    assert p['battery']['sample']==440 and not p['battery']['last_read_failed'] and p['battery']['read_error_lines']==1
    assert p['ram']['apfs']=={'sparse_warnings':1} and not c['radio']['samples']
    assert c['ram']['apfs']=={'checksum_lines':848,'flush_errno92_lines':32,'explicit_errno92':864,
                               'explicit_enospc':2} and c['ram']['checksum_addresses_observed']==6
    assert c['exit_signals']['SpringBoard.5']==5 and c['exit_signals']['cameracaptured.11']==2
    print('PASS isolated R59 primary and continuation replay, MPSS before CommCenter, gauge recovery, six RAM Data addresses')
