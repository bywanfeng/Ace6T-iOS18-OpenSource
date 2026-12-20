#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Audit the actual R64 image through R59–R63 isolation and extraction checks."""
from pathlib import Path
import contextlib, json, io, runpy, hashlib
if not __debug__: raise SystemExit('assertions required')
here=Path(__file__).resolve().parent
out=io.StringIO()
with contextlib.redirect_stdout(out):
    prev=runpy.run_path(str(here.parent/'r63/test-image.py'))
info=json.loads(out.getvalue())
ar,device,build,k,sha,per,entries=[prev[x] for x in ('ar','device','build','k','sha','per')]+[prev['r60']['entries']]
assert info['boot']!='24ba9d8c4507be2b' and info['release']=='R63'
assert not info['submitted'] and info['hardware']=='untested' and info['capture']=='absent'
assert info['addon']['files']==len(entries)==116
info['release']='R64'
headers=('PlrAdspGrant.hpp','PlrAdspRpc.hpp','PlrAdspTransport.hpp','PlrSpeakerProtection.hpp','PlrPlayback.hpp')
inputs=info['bound_source_sha256']
inputs.update(prev['r61']['verify_inputs'](tuple('package/'+s for s in headers)+(
 'package/PlrStationService.h','package/PlrStationRenew.h','scripts/plr_station.py','scripts/make-plr-addon.py'),device,ar/'device'))
for name in headers:
    assert per['adapted'][name]==inputs['package/'+name]==sha(build/'plr-peripherals'/name),name
for name in ('Ace6tWifiProbe.cpp','Ace6tWifiNet.cpp','Ace6tAdsp.cpp'):
    assert per['adapted'][name]==sha(build/'plr-peripherals'/name)
for name,labels in [('Ace6tWifiProbe.o',('wlanflow','wlanring')),('Ace6tAdsp.o',('adspctl','adomain','atfa'))]:
    data=(build/name).read_bytes()
    for label in labels:
        tag=('PLR '+label+' v1 ').encode()
        assert tag in k and tag in data,label
    assert info['objects'][name]==sha(build/name)
modules={}
for tag,size,expected in (
 ('rx',240612,'32fd5ab0135b1e4f537d532dd4771219859506a7e8c031d387aec0217cc6ec45'),
 ('tx',13484,'081d21f6e322df95094d265a1b3267fd7631ae67c80b79448f2a81b79039398c')):
    name='libtfadsp_sb5_5_'+tag+'.so'
    data=entries['fw/adsp/'+name]
    assert len(data)==size and hashlib.sha256(data).hexdigest()==expected and name.encode() in k
    modules[name]=expected
wifi=entries['input-bin/ace6t-wifi-dhcp']
for marker in ('SCNetworkSetGetSetID','SCNetworkInterfaceForceConfigurationRefresh','SCNetworkSetGetServiceOrder',
               'DHCPInfoGetOptionData','PLR wlanrenew v1 '):
    assert marker.encode() in wifi
rx=(build/'plr-peripherals/Ace6tWifiProbe.cpp').read_text()
assert 'plrDrainRx(' in rx and 'plrPostReturns(returned, fromReo)' in rx
assert 'plrReceiveError()' in rx and '(void)htc.refillData()' not in rx
speaker=(ar/'device/package/PlrSpeakerProtection.hpp').read_text()
assert 'struct SpeakerFeedback' in speaker and 'struct Snapshot' in speaker
play=(ar/'device/package/PlrPlayback.hpp').read_text()
assert 'observed.matches(' in play and 'fb.current(' in play and 'pair[i].off(' in play
assert not info['playback_enabled'] and not info['auto_start'] and not info['installed_mpss_firmware']
assert b'assign=0 audio_dma=0 play=0' in k
assert 'static const Binding *owner;' in (ar/'device/package/PlrAdspGrant.hpp').read_text()
info['r64']=dict(control='24ba9d8c4507be2b',last_device='f4aff8b5186474d0',
    wifi_renew_helper=hashlib.sha256(wifi).hexdigest(),wifi_path='unverified',
    tfa_modules=modules,audio_memory_owner=False,audio_dma=False,speaker_unmute=False,
    raw_local=True)
print(json.dumps(info,sort_keys=True,indent=2))
