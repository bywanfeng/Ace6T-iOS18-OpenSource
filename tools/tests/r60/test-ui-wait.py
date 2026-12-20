#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Run the actual XNU patch functions on synthetic saved states and clocks."""
from pathlib import Path
import runpy
import subprocess as sp
import tempfile
import os
here=Path(__file__).resolve().parent
root=here.parents[2]
x=root/'port-full74/device/patches/xnu'
lag=runpy.run_path(str(here/'test-ui-lag.py'))
hunks=lag['hunks']
wire=runpy.run_path(str(root/'tools/check-plr-ui.py'))
def added(h):
    return ''.join(line[1:] for line in h if line.startswith('+'))
wait=x/'plr-ui-wait.patch'
ipc=x/'plr-ui-ipc.patch'
first=added(next(hunks(ipc,lag['MSG'])))
for h in hunks(wait,lag['MSG']):
    before=''.join(line[1:] for line in h if line[0] in ' -')
    after=''.join(line[1:] for line in h if line[0] in ' +')
    if 'ipc_port_translate_send' in before:
        assert after.index('ipc_port_translate_send')<after.index('plr_ui_ipc_peer(dest_port)')<after.index('ip_mq_unlock')
        continue
    # The outer boundary before the added C body is an existing blank line.
    before,after=before.strip('\n'),after.strip('\n')
    assert first.count(before)==1,before
    first=first.replace(before,after)
exc=added(next(hunks(wait,'osfmk/kern/exception.c')))
execs=''.join(added(h) for h in hunks(wait,lag['EXEC']))
window=execs[execs.index('bool plr_ui_window_active('):execs.index('/* The Metal front end')]
pc=added(next(h for h in hunks(x/'plr-sb-trap.patch','osfmk/kern/exception.c') if 'plr_sb_user_pc(' in added(h)))
pc=pc[pc.index('static uintptr_t\nplr_sb_user_pc('):].split('\n}',1)[0]+'\n}\n'
assert 'vm_fault_disable();' in exc and 'copyin(' not in exc
fixture=(here/'test-trap.c').read_text().split('#define printf(')[0]
with tempfile.TemporaryDirectory() as d:
    d=Path(d)
    (d/'fixtures.h').write_text(fixture)
    (d/'observer.inc').write_text(pc+window+exc+'\n'+first)
    sp.run([os.environ.get('CC','clang'),'-std=c11','-O2','-Wall','-Wextra','-Werror','-Wno-unused-variable',
            '-fsanitize=address,undefined','-fno-sanitize-recover=all','-I',d,here/'test-ui-wait.c','-o',d/'test'],check=True)
    raw=sp.check_output([d/'test'])
probe=wire['Diagnostics']()
for line in raw.splitlines():
    assert wire['wire'].ui_metric(line),line
    probe.feed(line)
out=probe.summary()
assert out['observed']['PLR uiwait v1']==11
assert out['observed']['PLR uistall v1']==4
assert out['wait_records_lost']=={'Preferences':2}
a,b=out['longest_sampled_pending_ipc']
assert a['tid']==791 and a['peer_pid']==88 and a['wait_us']==4499000 and a['frames']==2
assert b['tid']==792 and b['peer_pid'] is None and b['frames']==0 and b['pc'] and b['lr']
assert out['ipc_pending_without_matching_end'][1]['tid']==792
done=out['longest_completed_ipc']
assert done[0]['wait_us']==4500000 and done[0]['peer_pid']==88 and done[0]['frames']==2
assert any(e['phase']==3 and e['frames']==0 and e['err'] for e in done)
assert b'fffffff007000000' not in raw
print('PASS actual wait observer + decoder, 4.5s, no return, idle-to-touch, real peer lookup site, no-fault, rebind and overflow')
