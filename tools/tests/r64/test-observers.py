#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Test R64 counters in the same receiver used by live and offline reports."""
from pathlib import Path
import sys
if not __debug__:raise SystemExit('assertions required')
root=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(root/'work/full74'))
from plrui import Health
observer=Health()
w=observer.device.wifi
a=observer.device.audio_transport
flow=b'PLR wlanflow v1 gen=3 n=7 dns_ok=31 dns_trunc=3 dns_error=4 syn=6 synack=5 bidir=4 port443=3 evict=1'
ring=b'PLR wlanring v1 gen=3 n=7 pending=1 moved=9 completed=9 invalid=0 duplicate=1 rxretry=3'
renew=b'PLR wlanrenew v1 ms=56000 issue=3 rc=0'
domain=b'PLR adomain v1 state=6 slots=32 banks=8 free=10 idle=3 rpc=0 pcm=0 owner=0'
tfa=b'PLR atfa v1 chip=0 read=1 revision=af control=1 flags0=2 flags1=9 manager=e0 flags3=3'
ctrl=b'PLR adspctl v1 state=3 modules=2 rpc=0 rpc_tx=0 rx_calls=0 amdb=0 amdb_tx=0 rpc_error=0 amdb_error=0 playback=0'
for s in (flow,ring,renew,domain,tfa,ctrl):
    observer.feed(b'FXLOG 1234567890.000 trace[14] '+s)
    observer.feed(s+b' payload')
    observer.feed(s[:-1])
assert not a and not w
observer.feed(flow)
assert w.get('unmatched')==1 and 'flow' not in w
observer.feed(b'Ace6t Wi-Fi: link up generation=3 frequency=5180 rssi=-41 snr=7')
for s in (flow,ring,renew,domain,tfa,tfa.replace(b'chip=0',b'chip=1'),ctrl):
    observer.feed(s)
assert w['flow']['bidir']==4 and w['ring']['moved']==9 and w['renew']['rc']==0
assert a['adomain']['owner']==0 and a['adspctl']['state']==3 and set(a['atfa'])=={'0','1'}
assert a['atfa']['0']['manager']==224 and 'internet' not in w
observer.feed(flow.replace(b'n=7',b'n=6'))
observer.feed(ring.replace(b'gen=3',b'gen=2'))
observer.feed(renew.replace(b'issue=3',b'issue=4'))
assert w['flow']['n']==7 and w['ring']['gen']==3 and w['unmatched']==3 and w['renew']['issue']==3
observer.feed(b'PLR exit request 77 ace6t-wifi-dhcp wait-status=9')
assert 'renew' not in w and 'ring' in w
observer.feed(renew)
observer.feed(b'Ace6t Wi-Fi: radio power=0 generation=4')
observer.feed(flow)
assert all(k not in w for k in ('association','flow','ring','renew'))
print('PASS R64 radio counters, stale boundary, helper exit, per-chip status and outer text isolation')
