#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Optional local evidence check on the R62 terminal snapshot, never phone access."""
from pathlib import Path
import collections
from datetime import datetime
import hashlib
import json
import mmap
import re
import sys

if not __debug__: raise SystemExit('Enable Python assertions.')
root=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(root/'work/full74'))
import plrui

boot='f4aff8b5186474d0'
snap=Path.home()/'Library/Application Support/Ace6T-iOS18/DeviceLogs/R62'/boot/'terminal-20261220-112105-963771060'
meta=json.loads((snap/'xnu-usb.json').read_bytes())
assert meta['boot_id']==boot and meta['sha256']=='4b62b7ca9c587a4474e63a7ba2b2a4b81267e1628e8e004f9ce382640f556ae6'
health=meta['ui_health']
clock=health['clock']
assert clock['numer']==125 and clock['denom']==3
decoder=plrui.Messages()
counts=collections.Counter()
stamps={}
markers={
    'missing': 'found no value for key Session Language in CFPrefsSearchListSource',
    'fallback': '-[AFPreferences _languageCodeWithFallback:] No language code saved',
    'plugin': 'PLR metal v1 role=4 event=',
    'bt_unavailable': 'Current bluetooth state : unavailable',
    'ask': 'Sharing/SFClient/wifiPasswordSharingAvailabilityWithCompletion',
    'timeout': 'Availability check timed out',
}
with (snap/'xnu.log').open('rb') as f, mmap.mmap(f.fileno(),0,access=mmap.ACCESS_READ) as z:
    assert hashlib.sha256(z).hexdigest()==meta['sha256']
    assert re.search(rb'^PLR uiedge v1 slot=1 .+ pid=600 tid=8301 ',z,re.M)
    assert re.search(rb'^PLR exec 600 Preferences\r?$',z,re.M)
    last=z.rfind(b'\nFXUI ')+1
    # Count only framed records. A quoted diagnostic is not a second kernel event.
    for hit in re.finditer(rb'^FXUI v2 us=\d+ src=4 pid=600 [^\n]*? tid=206d [^\n]*',z,re.M):
        u=decoder.feed(hit[0].rstrip(b'\r'))
        if not u: continue
        assert u['source']=='Preferences' and u['thread_id']==8301
        at=u['mach_ticks']*clock['numer']/clock['denom']/1e9
        counts['messages']+=1
        if 730.156391 <= at <= 731.656345: counts['frame4592']+=1
        if 'ask' in stamps and 'timeout' not in stamps: counts['subsequent_until_timeout']+=1
        for name,prefix in markers.items():
            if u['text'].startswith(prefix):
                if name=='missing' and 'Domain: com.apple.assistant.backedup,' not in u['text']: continue
                counts[name]+=1
                stamps.setdefault(name,at)
    counts['loss_type_700']=sum(1 for _ in re.finditer(rb'^FXUI v2 us=\d+ src=\d+ pid=\d+ n=\d+ type=700 ',z,re.M))
    assert counts['ask']==counts['timeout']==counts['subsequent_until_timeout']==1
    assert stamps['plugin']<stamps['ask'] and stamps['bt_unavailable']<stamps['ask']
    assert 10<stamps['timeout']-stamps['ask']<10.05
    assert counts['missing']>50000 and counts['fallback']>50000
    assert counts['frame4592']>0
    assert re.search(rb'^PLR uilag v1 ms=1113882 .*slot=1 .*hint=6 age=9991 ',z,re.M)
with (snap/'xnu-rx.jsonl').open('rb') as f:
    for line in f:
        p=json.loads(line)
        if p['offset']<=last<p['offset']+p['size']: break
    else: raise ValueError('missing final FXUI receipt')
gap=datetime.fromisoformat(meta['last_byte'])-datetime.fromisoformat(p['received'])
print(json.dumps(dict(boot=boot,observed=counts,first_device_s=stamps,host_last_fxui=p['received'],
                      host_tail_without_fxui_s=gap.total_seconds(),usb_bytes=health['usb_lost_bytes_last_cumulative'],
                      os_dropped_total=None,decoder=health['decoder']),indent=2))
