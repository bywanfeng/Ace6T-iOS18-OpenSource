#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Audit R62 host and payload, including the actual linked arm64e board members."""
from pathlib import Path
import io, json, contextlib, runpy, subprocess as sp

if not __debug__: raise SystemExit('assertions required')
here=Path(__file__).resolve().parent
output=io.StringIO()
with contextlib.redirect_stdout(output):
    prior=runpy.run_path(str(here.parent/'r61/test-image.py'))
info=json.loads(output.getvalue())
root,ar,build,k,sha,record,device,per,names=[prior[x] for x in
    ('root','ar','build','k','sha','record','device','peripherals','names')]
assert info['hardware']=='untested' and info['capture']=='absent' and not info['submitted']
assert not info['auto_start'] and not info['installed_mpss_firmware'] and not info['installed_abm']
assert info['boot'] not in ('27dd9857c1e9f76d','707a075d79b6f769',info['prior_pending'])
assert sha(ar.parent/'boot.img')==info['sha256'] and info['boot']==ar.parent.name
assert (ar.parent.parent/'touch-staged').read_text().strip()==info['boot']
assert info['local_raw'] and info['unresolved_kernel_symbols']==0
info['release']='R62'
sources=info['bound_source_sha256']
sources.update(prior['verify_inputs']((
    'scripts/plr_join.py','scripts/plr_wifi.py','scripts/plr_audio.py','scripts/plr_peripherals.py',
    'scripts/plr_presenter.py','package/PlrTestLog.inc','package/PlrUiTrace.h','package/PlrUsbLog.c',
    'package/PlrTouchDevice.cpp','package/PlrTouchDevice.hpp','package/PlrTouchTransport.cpp',
    'package/PlrAudioPcm.hpp','package/PlrAudioRoute.hpp','package/PlrDisplay.cpp','package/PlrDisplay.hpp',
    'package/PlrA829.cpp','package/PlrSwipe.hpp','package/PlrCadence.hpp','package/PlrPresent.hpp',
    'patches/xnu/plr-ui-lag.patch','patches/xnu/plr-backboard-abort.patch'),
    device,ar/'device'))
for f in ('plr_join.py','plr_wifi.py','plr_audio.py'):
    assert per['sources'][f]==sources['scripts/'+f],f
for f in ('PlrAudioPcm.hpp','PlrAudioRoute.hpp'):
    assert per['adapted'][f]==sources['package/'+f]==sha(build/'plr-peripherals'/f),f
for f in ('PlrDisplay.cpp','PlrTouchDevice.cpp','PlrTouchTransport.cpp','PlrUsbLog.c'):
    row,=[e for e in record['records'] if Path(e['source']).name==f]
    assert row['sha256']==sources['package/'+f]==sha(Path(row['source']))
for f in ('PlrTouchDevice.hpp','PlrCadence.hpp','PlrDisplay.hpp','PlrPresent.hpp','PlrSwipe.hpp'):
    assert sha(build.parents[1]/'kits/plr110'/f)==sources['package/'+f],f
stage=build/'plr-peripherals'
generators=runpy.run_path(str(device/'scripts/plr_presenter.py'))
assert (ar/'A829/PlrA829.cpp').read_text()==generators['adapt']('PlrA829.cpp',(device/'package/PlrA829.cpp').read_text())
worker=(stage/'Ace6tAdsp.cpp').read_text()
assert all(s not in worker for s in ('dma.open(','assign(true)','ace6t_audio_publish','rpc.start()'))
assert worker.count('qcom_glink_send(')==1
wifi=(stage/'Ace6tWifiProbe.cpp').read_text()
assert 'plrHtMode(' in wifi
net=(stage/'Ace6tWifiNet.cpp').read_text()
assert 'plrJoinTxReady' not in net and 'plrDataSlot' not in net
if 'bool sendEapol(' in wifi:
    # R66. Both sends now check the result of the actual reservation.
    assert wifi.count('if (!htc.sendEapol(')==wifi.count('htc.sendEapol(')==2
    assert 'htc.sendEapol(mac, bss.bssid, second, stationM2 != 0)' in wifi
    assert 'htc.sendEapol(mac, bss.bssid, fourth, stationM2 == 2, true)' in wifi
    eap=wifi.split('bool sendEapol(',1)[1].split('template <typename Poll>',1)[0]
    steps=['drainTxReturns();','const unsigned slot = plrDataSlot(readTclTail());',
           'if (slot >= kTxEntries) return false;', 'if (m4) m4Cookie = slot + 1;',
           'sendEthernet(frame, sizeof(frame), !station, 6, true, slot);','return true;']
    offsets=[eap.index(s) for s in steps]
    assert offsets==sorted(offsets) and eap.count('sendEthernet(')==1
    assert '!(available & (available - 1u))' in wifi and 'plrJoinTxReady' not in wifi
else:
    assert wifi.count('htc.plrJoinTxReady()')==2
assert 'plr-backboard-abort.patch' in (ar/'device/patches/xnu/series').read_text().splitlines()
objects={
    'Ace6tWifiNet.late.o':('wlandaemon','wlanstop'),
    'Ace6tWifiProbe.o':('wlanrx','wlanidle','joinrx'),
    'PlrDisplay.o':('pace','gapstat'),
    'PlrA829.o':(), 'PlrTouchDevice.late.o':(),
    'PlrTouchTransport.o':('touchio','touchmark','touchstat'),
    'PlrUsbLog.o':('usbq',),
    'Ace6tAudioService.late.o':(), 'Ace6tAdsp.o':('aroute','acredit')
}
for name,markers in objects.items():
    obj=build/name
    data=obj.read_bytes()
    assert sp.check_output(['xcrun','ar','p',build/'libPlrTouch.a',name])==data+b'\n'*(-len(data)%8),name
    info['objects'][name]=sha(obj)
    assert info['objects'][name]==record['objects'][name],name
    for label in markers:
        token=('PLR '+label+' v1 ').encode()
        assert token in k and token in data,label
assert b'PLR BBabort v1 ' in k and b'PLR BBpc v1 ' in k
assert {'_assert_wait_deadline','_thread_block','_plr_last_hid'}<=names(build/'PlrTouchTransport.o','-uj')
assert any('IORegistryEntry18getGenerationCount' in x for x in names(build/'PlrTouchDevice.late.o','-uj'))
radio='__Z28ace6t_wifi_net_radio_enabledv'
assert radio in names(build/'Ace6tWifiProbe.o','-uj') and radio in names(build/'Ace6tWifiNet.late.o','-gj')
assert all(s in prior['base']['syms'] and s.encode() in k for s in (radio,'_plr_audio_stage_period','_plr_audio_complete_period'))
assert all(m in prior['log'] for m in (b'PLR uimon v1 ',b'FXUI v2 us=')) and b'privacy=protected' not in prior['log']
assert '10copyScaledENS_7SurfaceES0_b' in sp.check_output(['xcrun','nm','-j',build/'PlrA829.o'],text=True)
info.update(r62_members=objects,software_touch_deadline_us=1000,active_tail_us=8000,
            controller_sample_hz=None,observed_fps=None,wifi_connected='unverified',
            display_pacing='software retirement only',backboard_abort_frames=32,
            local_monitor=True,playback_enabled=False,recording_enabled=False)
print(json.dumps(info,sort_keys=True,indent=2))
