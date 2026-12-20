#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Validate this R61 stage, its source archive, compiled objects and readers."""
from pathlib import Path
import contextlib
import io
import json
import runpy
import subprocess as sp

if not __debug__:
    raise SystemExit("assertions required")
here=Path(__file__).resolve().parent
out=io.StringIO()
with contextlib.redirect_stdout(out):
    previous=runpy.run_path(str(here.parent/'r60/test-image.py'))
info=json.loads(out.getvalue())
root,ar,build,k,sha,base=[previous[x] for x in ('root','archive','build','k','sha','r')]
record=base['record']
info['release']='R61'
assert info['hardware']=='untested' and info['capture']=='absent' and not info['submitted']
assert info['auto_start'] is False and not info['active_modem_client']
assert info['addon']['data_space_v1'] and info['local_raw'] and info['addon']['files']==116
assert info['room']>0
assert info['boot']==ar.parent.name
device=root/'port-full74/device'
def verify_inputs(files,src,dst):
    result={}
    for f in files:
        result[f]=sha(src/f)
        assert result[f]==sha(dst/f),f
    return result

info['readers']=verify_inputs(('check-plr-ui.py','check-plr-swipe.py','check-plr-session.py',
    'check-plr-run.py','check-plr-lag.py','check-plr-prefix.py','watch-ios-log.py'),root/'tools',ar/'tools')
info['host']=verify_inputs(('xnuusb.py','plrui.py','plrprogress.py','plrspace.py','plrlogprivacy.py',
    'bootresult.py','plrtrap.py','pack.py'),root/'work/full74',ar)
members=info['bound_source_sha256']
members['verify.py']=sha(ar/'verify.py')
assert members['verify.py']==sha(root/'port-full74/verify.py')
members.update(verify_inputs(('scripts/plr_addon_verify.py','package/PlrDataSpace.h',
    'scripts/build-plr-volumes.py','package/PlrMpssWorker.cpp','package/PlrMpssWorker.hpp'),
    device,ar/'device'))
assert previous['vrecord']['checks']['data_core']==members['volatile/PlrVolatileCore.hpp']
assert b'PLR rampack v1' in (previous['vol']/'Group.late.o').read_bytes()
peripherals=record['checks']['peripherals']
adapted=peripherals['adapted']
for f in ('PlrMpssWorker.cpp','PlrMpssWorker.hpp'):
    assert adapted[f]==members['package/'+f]
for f in ('Ace6tPmicPower.cpp','Ace6tWifiNet.cpp','Ace6tWifiProbe.cpp','Ace6tWifiNet.h','Ace6tAdsp.cpp'):
    assert adapted[f]==sha(build/'plr-peripherals'/f)
assert peripherals['sources']['plr_wifi.py']==members['scripts/plr_wifi.py']
assert b'plrScanPublishLocked' in (build/'plr-peripherals/Ace6tWifiNet.cpp').read_bytes()
assert b'filter.channels &' in (build/'plr-peripherals/Ace6tWifiProbe.cpp').read_bytes()
source=(ar/'A829/Ace6tA829Buffers.h').read_bytes()
assert source.count(b'tablesDirty')==7 and b'hadUnmaps' not in source
assert b'*changedOut = tablesDirty;\n        tablesDirty = false;' in source
assert b'if (tableChanged)' in (ar/'A829/Ace6tA829GmuDdr.cpp').read_bytes()
for f in ('Ace6tA829Buffers.h','Ace6tA829GmuDdr.cpp'):
    assert sha(ar/'A829'/f)==sha(build/'plr-a829'/f)==record['checks']['gpu']['source'][f]
for f in ('PlrMpssWorker.o','Ace6tA829GmuDdr.o','PlrA829.o','Ace6tWifiProbe.o'):
    data=(build/f).read_bytes()
    assert sp.check_output(['xcrun','ar','p',build/'libPlrTouch.a',f])==data+b'\n'*(-len(data)%8)
    info['objects'][f]=sha(build/f)
    assert info['objects'][f]==record['objects'][f]

def names(file,flags):
    return set(sp.check_output(['xcrun','nm',flags,file],text=True).splitlines())
wifi='__Z20ace6t_wifi_net_startPKhjj'
for group in (base['syms'],names(build/'Ace6tWifiProbe.o','-uj'),
              names(build/'Ace6tWifiNet.late.o','-gj')):
    assert {s for s in group if s.startswith('__Z20ace6t_wifi_net_start')}=={wifi}
assert wifi.encode() in k
info['wifi_entry']=wifi
worker=build/'PlrMpssWorker.o'
assert '__mod_init_func' not in sp.check_output(['xcrun','otool','-l',worker],text=True)
api={'_plr61_mpss_'+s for s in ('enter','pump','leave')}
calls={'_plr59_'+s for s in ('mpss_auth','attach','poll','stop','qmux_bind','qmux_submit','qmux_take')}
imports=names(worker,'-uj')
assert {s for s in imports if s.startswith('_plr59_')}==calls
assert '_plr_mpss_glink_init' not in imports
assert api<=names(worker,'-gj') and api<=names(build/'Ace6tPmicPower.o','-uj')
assert api<=base['syms'] and all(s.encode() in k for s in api)
assert not names(previous['unstripped'],'-uj')
assert any('12runtimeClock' in x for x in previous['native_names'])
assert any('UimWorker4post' in x for x in previous['native_names'])
assert not any('UimWorker4post' in x for x in names(build/'libPlrTouch.a','-uj'))
assert not any('native_ufs' in s or 'Sm8750Scm' in s or 'vnode_' in s or 'IOLog' in s for s in imports)
assert b'PLR radio worker_bytes=%u auto_start=0' in k
assert b'PLR apm v1 step=' in k and b'PLR rampack v1' in k
assert b'PLR apm v1 step=' in (build/'Ace6tAdsp.o').read_bytes()
log=previous['entries']['input-bin/fuxi-logdump']
assert all(s in log for s in (b'PLR fswatch v1 ',b'PLR fsbegin v1 ',b'PLR fsstat v1 ',b'/private/var\0'))
info.update(serial_worker=dict(consumer=sorted(api),calls=sorted(calls),handoff_issuer=False,
            activation=False,card_status='unverified'),unresolved_kernel_symbols=0,
            wifi_channel_request=True,display_retry=True,ram_pack=True,apm_status=True,
            data_space_probe=True,additional_kernel_markers=['PLR apm v1','PLR rampack v1'])
print(json.dumps(info,indent=2,sort_keys=True))
