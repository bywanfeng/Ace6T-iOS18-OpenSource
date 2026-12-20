#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Simulate the collector using an ordinary private file. Never access a device."""
import hashlib
import json
import os
from pathlib import Path
import runpy
import sys
import tempfile
from types import SimpleNamespace
from unittest.mock import patch

here=Path(__file__).resolve().parent
root=here.parents[2]
sys.path.insert(0,str(root/'work/full74'))
import xnuusb
import plrui
if not __debug__: raise SystemExit('assertions required')
ui=runpy.run_path(str(root/'tools/check-plr-ui.py'))
scratch=root/'work/r60-scratch/stream'
scratch.mkdir(parents=True,exist_ok=True)
banner=b'PLR XNU USB CDC ACM v1'
head=b'FXUI v1 us=20 src=1 pid=7 n=1 k=1 i=0 end=1 cut=0 '
panic=b'PLR FIRST panic(cpu 0 caller 0x1234): synthetic\n'
raw=(head+banner+b'\n'+head+b'QCOM USB LOSS overflow=2 contention=3 transport=4\n'+banner+b'\r\n'+
     b'FXLOG local stream open all=1 labels=42 flags=120 log=1 trace=1 objc=1 monitor=1\n'+
     (b'X'*125+b'\r\n')*6200+panic+b'not yet terminated')
token='abc0000000000bad'

def exercise(base,disk):
    folder=base/token
    folder.mkdir()
    (folder/'SIMULATION.txt').write_text('Host-only test. No submission, no boot image.\n')
    source=folder/'ordinary-file.fixture'
    source.write_bytes(raw)
    info=dict(nonce=token,machine='PLR110',build='22G100',donor='D74AP',kernel='a'*64,image_sha256='b'*64,
              payload=dict(kernel_args=['plr-ui-lag=1'],gpuaddon_checks={'local_ui':True}))
    (folder/'boot.json').write_text(json.dumps(info))
    notifications=[]
    def notify(item):
        if item['state']=='receiving': assert item['bytes']<=512*1024
        notifications.append(item)
    snapshots=[]
    original=plrui.LocalView.report
    def report(view,stats,left):
        original(view,stats,left)
        if 'panic_offset' in stats: snapshots.append(dict(stats))
    with patch.object(xnuusb,'serial_port',return_value=(True,{str(source)})),patch.object(xnuusb,'prepare',return_value=None),\
         patch.object(xnuusb.shutil,'disk_usage',return_value=SimpleNamespace(free=disk)),\
         patch.object(plrui.LocalView,'report',new=report):
        meta=xnuusb.collect(folder,wait=2,notify=notify)
    recorded=(folder/'xnu.log').read_bytes()
    assert hashlib.sha256(recorded).hexdigest()==meta['sha256'] and meta['redacted_lines']==0
    assert meta['ui_health']['usb_loss_notices']==0
    assert notifications[-1]==meta
    if disk<=xnuusb.LOCAL_FREE_RESERVE:
        assert meta['state']=='disk-limit' and recorded==raw[:65536]
        assert meta['filesystem_free_bytes']==disk
        assert 'low_disk_space' in meta['ui_health']['warnings']
        return
    assert recorded==raw and meta['state']=='disconnected' and meta['banner']
    assert meta['panic_offset']==meta['first_panic_offset']==raw.index(panic)
    assert snapshots and notifications[-1]['panic_offset']==raw.index(panic)
    # Keep synthetic identity metadata in RAM only. Require the live monitor to
    # reject an actual simulation flag, stale identities and non-local policy.
    def metadata(place,name):
        assert place==folder
        if name=='submitted.json':
            return dict(requested_nonce=token,image=info['image_sha256'],kernel=info['kernel'],
                        partition_writes_requested=False,mode='boot-and-serve',phase='fastboot-boot')
        assert name=='boot.json'
        return info
    with patch.dict(ui['session'],{'metadata':metadata}):
        invalid=ui['session']['Invalid']
        try: ui['monitor'](folder,meta)
        except invalid: pass
        else: raise AssertionError('accepted simulation marker')
        # Simulate an unmarked folder in memory only. Keep the actual fixture marked.
        existing=Path.exists
        def exists(path): return False if path==folder/'SIMULATION.txt' else existing(path)
        with patch.object(Path,'exists',exists):
            provisional=ui['monitor'](folder,{**meta,'state':'receiving'})
            assert provisional['provisional'] and not provisional['verified_sha256']
        for kw in [dict(privacy='plr-v1'),dict(redacted_lines=1),dict(boot_id='0011'),dict(simulation=True),
                   dict(bytes=len(raw)+1)]:
            try:
                with patch.object(Path,'exists',exists): ui['monitor'](folder,{**meta,**kw})
            except invalid: pass
            else: raise AssertionError('accepted invalid provisional claim')
    print('PASS regular-file collector, live prefix, true late panic, bounded notification, quoted markers, identity and rejection')
def rate(base):
    start=10**12
    with patch.object(plrui.time,'monotonic_ns',return_value=start) as clock:
        v=plrui.LocalView(base,20000)
        for j in range(1,71):
            clock.return_value=start+j*10**9
            v.record(b'x'*(99 if j>10 else 199)+b'\n')
        stats={}
        v.report(stats,1000)
        h=stats['ui_health']
        assert (h['recent_bytes_s'],h['rate_window_s'],h['capacity_remaining_bytes'])==(100,60,12000)
        assert h['estimated_capacity_s']==120 and 'size_before_time_limit' in h['warnings']
        clock.return_value=start+200*10**9
        v.report(stats,100)
        assert stats['ui_health']['recent_bytes_s']==0 and stats['ui_health']['estimated_capacity_s'] is None
        v.record(b'a'*599+b'\n')
        v.report(stats,100)
        assert stats['ui_health']['recent_bytes_s']==10 and stats['ui_health']['rate_window_s']==60
        v.flush()
    print('PASS rolling 60-second rate, disk stop, idle and capacity warning')
for disk in (100*1024**3,1024**3):
    with tempfile.TemporaryDirectory(dir=scratch) as tmp:
        exercise(Path(tmp),disk)
        if disk<=xnuusb.LOCAL_FREE_RESERVE: rate(Path(tmp))
