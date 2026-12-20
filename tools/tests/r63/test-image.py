#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read the staged FAT, its actual kernel, ADT and jobs using the earlier extraction gates."""
from pathlib import Path
import contextlib, json, io, runpy, struct, subprocess as sp
if not __debug__: raise SystemExit('assertions required')
here=Path(__file__).resolve().parent
out=io.StringIO()
with contextlib.redirect_stdout(out):
    prev=runpy.run_path(str(here.parent/'r62/test-image.py'))
info=json.loads(out.getvalue())
r61=prev['prior']
r60=r61['previous']
ar,root,device,build,k,sha,per,names=[prev[x] for x in ('ar','root','device','build','k','sha','per','names')]
assert info['boot']!='f4aff8b5186474d0' and info['release']=='R62'
assert not info['submitted'] and info['hardware']=='untested' and info['capture']=='absent'
info['release']='R63'
inputs=info['bound_source_sha256']
inputs.update(r61['verify_inputs']((
 'board.toml','package/PlrAudioFirmware.h','package/PlrAudioLease.h','package/PlrAudioControl.hpp',
 'package/PlrAudioRuntime.hpp','package/PlrAudioIntent.inc','package/PlrBootLease.inc','package/PlrWifiConfig.c',
 'scripts/build-plr-turnip.py','scripts/build-plr-userspace.py','patches/xnu/series',
 'patches/xnu/plr-session-language.patch','patches/adrenometal/plr-async-pipelines.patch',
 'patches/adrenometal/plr-wifi-ui.patch'),device,ar/'device'))
info['host'].update(r61['verify_inputs'](('darwin.py','plrloader.py'),root/'work/full74',ar))
assert (ar/'device/patches/xnu/series').read_text().splitlines()[-1]=='plr-gpu-addon.patch'
def check_placeholder(raw):
    seen=[]
    def walk(start,path):
        count,nodes=struct.unpack_from('<II',raw,start)
        pos=start+8
        assert 0<count<10000 and nodes<10000 and len(path)<128
        props={}
        for _ in range(count):
            key,length=struct.unpack_from('<32sI',raw,pos)
            pos+=36
            key=key.rstrip(b'\0')
            length &= 0xffffff
            assert key not in props or key not in (b'name',b'plr-audio-reservation')
            props[key]=raw[pos:pos+length]
            pos+=(length+3)&~3
        path=path+[props[b'name'].rstrip(b'\0')]
        if b'plr-audio-reservation' in props:
            assert props[b'plr-audio-reservation']==bytes(64)
            seen.append(path[1:])
        for _ in range(nodes):pos=walk(pos,path)
        return pos
    assert walk(0,[])==len(raw) and seen==[[b'chosen']]
check_placeholder(r60['d']['data']['kernel.macho.adt'])
assert b'plr-audio-reservation' in r60['plrloader'].DRIVER.read_bytes()
assert b'plr-audio-reservation' in k
for f in ('PlrAudioLease.h','PlrAudioControl.hpp','PlrAudioRuntime.hpp','PlrAudioIntent.inc'):
    assert per['adapted'][f]==inputs['package/'+f]==sha(build/'plr-peripherals'/f)
for f in ('PlrAudioFirmware.h','PlrAudioLease.h'):
    assert 'port-full74/device/package/'+f in r60['state']['inputs']
assert '_plr_audio_boot' in names(build/'Ace6tAdsp.o','-gj')
assert '_plr_audio_request_intent' in names(build/'Ace6tAdsp.o','-uj')
assert '_plr_audio_request_intent' in names(build/'QcomGlink.o','-gj')
assert '_plr_audio_boot' in names(r60['vol']/'PlrVolumeProvider.o','-uj')
member=sp.check_output(['xcrun','ar','p',build/'libPlrTouch.a','QcomGlink.o'])
data=(build/'QcomGlink.o').read_bytes()
assert member==data+b'\n'*(-len(data)%8)
info['objects']['QcomGlink.o']=sha(build/'QcomGlink.o')
assert info['objects']['QcomGlink.o']==prev['record']['objects']['QcomGlink.o']
assert per['adapted']['QcomGlink.c']==sha(build/'plr-peripherals/QcomGlink.c')
assert any('ace6t_wifi_net_commit_tx' in name for name in names(build/'Ace6tWifiNet.late.o','-gj'))
assert any('ace6t_wifi_net_commit_tx' in name for name in names(build/'Ace6tWifiProbe.o','-uj'))
assert b'Session Language' in k and info['addon']['bytes']<=43007120
for label in ('areserve','aprotect','aintent','osloss','sessionlang','wlanq','wlanpath','wlanip','wlancache','wlansurvey'):
    assert ('PLR '+label+' v1 ').encode() in k,label
for label in (b'_ifnet_enqueue',b'_ifnet_dequeue',b'_ifnet_start',b'_mbuf_tag_allocate'):
    assert label.decode() in names(build/'Ace6tWifiNet.late.o','-uj'),label
for marker in (b'org.unixnu.plr63.pipeline.0',b'org.unixnu.plr63.pipeline.1',b'PLR wifiui v1',
               b'WFAirportViewController',b'supportsWiFiPasswordSharing'):
    assert marker in r60['plugin'],marker
for marker in (b'FXUI v3 src=',b'PLR uireopen v1 ',b'FXUI v2 us='):
    assert marker in r60['log'],marker
assert b'PLR wlanroute v1 ' in r60['entries']['input-bin/ace6t-wifi-dhcp']
wifi=r60['jobs']['/System/Library/LaunchDaemons/org.unixnu.wifi-dhcp.plist']
assert wifi['KeepAlive'] is True and wifi['ThrottleInterval']==30
assert wifi['EnablePressuredExit'] is False
assert r60['job']['KeepAlive'] is True and r60['job']['EnablePressuredExit'] is False
assert b' route=%d apply=%d' in r60['entries']['input-bin/ace6t-wifi-dhcp']
assert b'SCNetworkServiceGetEnabled' in r60['entries']['input-bin/ace6t-wifi-dhcp']
assert b'SCPreferencesApplyChanges' in r60['entries']['input-bin/ace6t-wifi-dhcp']
assert wifi['ProgramArguments']==['/usr/bin/ace6t-wifi-dhcp']
assert info['unresolved_kernel_symbols']==0 and not info['playback_enabled']
assert not info['auto_start'] and not info['installed_mpss_firmware']
info['r63']=dict(control='f4aff8b5186474d0',wifi_start=True,network_reachability='unverified',
    wifi_helper_restart_s=30,mtl_compiler_queues=2,ui_guard='PLR110 22G100 Preferences',
    audio_adt_placeholder_bytes=64,audio_physical_ownership='unverified',audio_dma=False,
    active_output=False,local_wire=[2,3],local_log_idle_grace_s=90)
print(json.dumps(info,sort_keys=True,indent=2))
