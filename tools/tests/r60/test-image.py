#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""R60 actual staged image, source correspondence, image isolation and owner policy."""
from pathlib import Path
import contextlib
import io
import json
import plistlib
import re
import runpy
import subprocess as sp
import sys

if not __debug__: raise SystemExit('assertions required')
here=Path(__file__).resolve().parent
root=here.parents[2]
previous=io.StringIO()
with contextlib.redirect_stdout(previous):
    r=runpy.run_path(str(here.parent/'r59/test-image.py'))
info=json.loads(previous.getvalue())
d=r['d']
folder,archive,k,entries,sha,build=r['folder'],d['archive'],r['k'],d['entries'],r['sha'],r['build']
sys.path.insert(0,str(root/'work/full74'))
import plrui
import xnuusb
import plrloader
sys.path.insert(0,str(root/'work/mu-panel/provider'))
import audit as firmware_audit
boot=json.loads((folder/'boot.json').read_bytes())
state=plrloader.check(boot['payload'])
assert state==json.loads((archive/'plr-loader.json').read_bytes())
assert state['driver']['sha256']==boot['darwinboot'] and state['driver']['radio_spans']==8
with (folder/'boot.img').open('rb') as f:
    f.seek(4096+0x400000)
    fd=f.read(0x300000)
actual=plrloader.verify_firmware(fd,firmware_audit,plrloader.DRIVER.read_bytes())
assert actual['fd_sha256']==boot['firmware']
assert boot['loader_checks']==dict(actual,receipt_sha256=sha(archive/'plr-loader.json'),
                                 inputs=len(state['inputs']),diagnostic=True)
adt=runpy.run_path(str(here/'test-radio-map.py'))['adt_check']
info['loader']=dict(actual,inputs=len(state['inputs']),objects=state['objects'],driver=state['driver'],
                    placeholder=adt(d['data']['kernel.macho.adt']),physical_grant='unverified')
assert xnuusb.local_ui_profile(folder) and info['addon']['local_ui'] is True
assert info['addon']['icon_cpu'] is True and not info['cellular_log_filter']
assert info['addon']['processes']==len(plrui.wire.UI_NAMES)==42
assert info['addon']['cdhashes']==8 and info['addon']['jobs']==633
assert info['capture']=='absent' and not info['submitted'] and info['hardware']=='untested'
assert not (folder/'xnu-usb.json').exists() and not (folder/'live.log').exists()
assert not any(name in d['args'] for name in ('gpu-trace=1','cs-exact=1','vsync=120'))
assert {'plr-ui-lag=1','plr-same-build=1','wd=1','plr-a829=1'}<=set(d['args'])
kernel_markers=[
    b'PLR peers v1 sample=',b'PLR usbq v1 pending=',
    b'PLR rmap v1 valid=1',b'PLR rspan v1 id=',b'PLR audio v1 phase=',b'AudioPdHeap\0',
    b'PLR radio v3 sample=%u elapsed_s=%u changed=%u auth=%u ready=%u port_errno=%d',
    b'PLR MPSS v2 sample=%u elapsed_s=%u changed=%u result=%u items=%u state=%u restart=%u',
    b'PLR radio worker_bytes=%u auto_start=0', b'PLR ramdisk v1', b'PLR ramio v1', b'PLR ramfirst v1',
    b'PLR ramslab v1', b'PLR ramwatch v1', b'PLR data T',
    b'PLR SB trap', b'PLR uilag v1', b'PLR uiipc v1', b'PLR uiedge v1', b'PLR uiwaitloss v1',
    b'uistall\0',b'uiwait\0',b'PLR gpu v1',b'PLR gpuwait v1',b'PLR gpuack v1',
    b'PLR present v1',b'PLR swipe v1',b'PLR gap v1',b'PLR gapstat v1',
    b'PLR wlan v2',b'PLR wlan v3',b'PLR dhcpparent v1',b'QCOM USB LOSS',b'plr-ui-lag',
]
for marker in kernel_markers:
    assert marker in k,marker
actual_names={'_plr_swipe_poll','_plr_ui_sample','_plr_last_hid','_plr_ui_gpu_thread','_plr_ui_sched',
              '_plr_ui_wait_begin','_plr_ui_wait_end','_plr_ui_wait_hold','_plr_ui_wait_drain',
              '_plr_ui_window_overlaps','_plr_ui_ipc_take'}
unstripped=build.parent/'xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/mach.development.bcm2837.unstripped'
native_names=set(sp.check_output(['nm','-j',unstripped],text=True).splitlines())
assert actual_names<=native_names,sorted(actual_names-native_names)
for binary in (k,(build/'libPlrTouch.a').read_bytes(),(root/r['native']['native']).read_bytes()):
    for disabled in (b'PLR58OFF',b'_plr_c11_plan',b'PlrC11Mdt.o',b'_pong_modem_start_optional',
                     b'_plr_ms_bind',b'_plr_ms_begin',b'_plr_ms_finish',b'PlrC11Memshare.o'):
        assert disabled not in binary,disabled
assert not [s for s in entries if re.search(r'(\bipa_fws|modem|mpss)',s,re.I)]
for f in ('bootresult.py','xnuusb.py','plrlogprivacy.py','plrui.py','plrprogress.py','plrtrap.py','roundtrip.py','portlog.py','selected.py',
          'pack.py','darwin.py','loader.sh','build-fw.sh','plrloader.py'):
    assert sha(archive/f)==sha(root/'work/full74'/f),f
bound={}
for f in ('package/PlrMpssPong.hpp','package/PlrMpssSchedule.hpp','package/PlrTestLog.inc',
          'package/PlrRadioMap.h','package/PlrBootLease.inc','package/PlrVolumeProvider.cpp',
          'package/PlrSmemPeers.hpp','package/PlrMpssSnapshot.hpp',
          'package/PlrLcsMetric.h','package/PlrLcsProbe.m','package/PlrGraphicProbe.inc',
          'package/PlrGraphicMetric.h','package/PlrIconProbe.m','package/PlrAudioDiagnostic.hpp',
          'patches/plr-darwin-audio.patch','scripts/plr_audio.py',
          'package/PlrUiTrace.h','package/PlrDisplay.cpp','package/PlrUsbLog.c','package/PlrA829UserClient.cpp',
          'patches/xnu/series','patches/xnu/plr-ui-wait.patch','patches/xnu/plr-dhcp-parent.patch',
          'patches/adrenometal/plr-interaction-time.patch','patches/adrenometal/plr-portrait-reflection.patch',
          'scripts/plr_peripherals.py','scripts/plr_usblog.py','scripts/plr_wifi.py','scripts/plr_mpss_link.py',
          'scripts/plr_presenter.py','scripts/build-plr-turnip.py','scripts/build-plr-userspace.py'):
    h=sha(archive/'device'/f)
    assert h==sha(root/'port-full74/device'/f),f
    bound[f]=h
for f in ('PlrVolatileCore.hpp','PlrVolatileData.cpp'):
    assert sha(archive/'volatile'/f)==sha(root/'work/island/driver'/f)
    bound['volatile/'+f]=sha(archive/'volatile'/f)
for f in ('PlrModemRuntime.hpp','PlrModemRuntime.cpp','PlrMpssClient.cpp','PlrMpssPong.hpp',
          'PlrMpssOwner.hpp','PlrMpssProtocol.hpp','PlrMpssQmux.hpp','PlrMpssLink.hpp',
          'PlrRmtfsRam.hpp','PlrRmtfsQmi.hpp','PlrRmtfsQrtr.hpp'):
    digest=sha(archive/'device/package'/f)
    assert digest==sha(root/'port-full74/device/package'/f)==sha(build/'plr-peripherals'/f),f
    assert digest==r['record']['checks']['peripherals']['adapted'][f],f
    bound['package/'+f]=digest
for f in ('PlrMpssGlink.c','PlrMpssGlink.h','PlrMpssSchedule.hpp','PlrSmemPeers.hpp'):
    assert f in r['record']['checks']['peripherals']['adapted']
for f in ('Ace6tA829PageTable.h','Ace6tA829Buffers.h','PlrA829.cpp'):
    h=sha(archive/'A829'/f)
    assert h==sha(build/'plr-a829'/f)==r['record']['checks']['gpu']['source'][f]
assert b'LeafClean' in (archive/'A829/Ace6tA829PageTable.h').read_bytes()
for f in ('PlrA829UserClient.late.o','Ace6tWifiNet.late.o','PlrDisplay.o','PlrUsbLog.o','Ace6tAdsp.o'):
    digest=sha(build/f)
    assert digest==r['record']['objects'][f],f
    # Darwin ar pads an unaligned Mach-O archive member to the next
    # 8-byte boundary with LF. Compare the whole member including padding.
    contents=(build/f).read_bytes()
    archived=sp.check_output(['xcrun','ar','p',build/'libPlrTouch.a',f])
    assert archived==contents+b'\n'*(-len(contents)%8),f
    info['objects'][f]=digest
adsp=build/'Ace6tAdsp.o'
dep=sp.check_output(['xcrun','nm','-uj',adsp])
for symbol in (b'Sm8750ScmAssignMemory',b'ArmSmmu4K',b'ace6t_audio_publish',b'ace6t_audio_period'):
    assert symbol not in dep
assert all(s in dep for s in (b'_SecureDTGetProperty',b'plr_motion_open',b'ace6t_wifi_survey_start'))
checks=r['record']['checks']['peripherals']
assert checks['sources']['plr_audio.py']==bound['scripts/plr_audio.py']
assert checks['adapted']['PlrAudioDiagnostic.hpp']==bound['package/PlrAudioDiagnostic.hpp']
assert checks['adapted']['Ace6tAdsp.cpp']==sha(build/'plr-peripherals/Ace6tAdsp.cpp')
vol=build.parent/'plr-volumes'
provider='PlrVolumeProvider.o'
vrecord=json.loads((vol/'build.json').read_bytes())
assert vrecord['archive']==sha(vol/'libPlrVolumes.a')==r['native']['archives']['PlrVolumes']['sha256']
info['volume_archive']=vrecord['archive']
group,=[e for e in vrecord['records'] if Path(e['source']).name=='Group.cpp']
bound['volatile/Group.cpp']=sha(archive/'volatile/Group.cpp')
assert group['sha256']==bound['volatile/Group.cpp']==sha(root/'src/volumes/Group.cpp')
assert (archive/'volatile/PlrVolatileData.cpp').read_bytes().split(b'\nIOReturn plr_publish_volatile_data(')[0]==(vol/'DataBody.inc').read_bytes()
for member in ('Group.late.o','PlrBootSample.o'):
    data=(vol/member).read_bytes()
    assert vrecord['objects'][member]==sha(vol/member)
    part=sp.check_output(['xcrun','ar','p',vol/'libPlrVolumes.a',member])
    assert part==data+b'\n'*(-len(data)%8)
    if member=='Group.late.o':
        assert all(m in data for m in (b'PLR ramwatch v1',b'PLR ramslab v1',b'PlrVolatileData7doUnmap'))
    info['objects'][member]=sha(vol/member)
buf=(vol/provider).read_bytes()
assert vrecord['objects'][provider]==sha(vol/provider) and b'PLR rspan v1 id=' in buf
assert sp.check_output(['xcrun','ar','p',vol/'libPlrVolumes.a',provider])==buf+b'\n'*(-len(buf)%8)
info['objects'][provider]=sha(vol/provider)
barriers={}
for f,ins in [('PlrMpssClient.o','osh'),('Ace6tPmicPower.o','oshld')]:
    assembly=sp.check_output(['xcrun','otool','-tvV',build/f],text=True)
    n=len(re.findall(r'\bdmb\s+'+ins+r'\b',assembly))
    assert n>0,(f,ins)
    barriers[f]=dict(instruction='dmb '+ins,count=n)
log=entries['input-bin/fuxi-logdump']
for marker in (b'FXUI v2 us=',b' mt=%llx tid=%llx lv=%x',b'PLR uiclock',b'PLR uiflow',b'PLR uievent',
               b'PLR uistat v2',b'attempts=%llu sent=',b'all=1 labels=%u flags=120',
               b'os_trace_copy_formatted_message',b'os_activity_stream_set_event_handler',
               b'activityEventFromStreamEntry:',b'eventMessage'):
    assert marker in log,marker
assert all(s.encode()+b'\0' in log for s in plrui.wire.UI_NAMES)
assert all(s not in log for s in (b'privacy=protected',b'critical lines throttled',b'/etc/logdump/processes.txt'))
bundle='addons/NativeAdrenoMetal.bundle/'
plugin=entries[bundle+'NativeAdrenoMetal']
for marker in (b'PLR_ICON_CPU',b'PLR gputime v1',b'PLR gputhread v1',b'PLR metal v1',
               b'PlrPortraitFunction',b'PLR_METAL_CLOCK',b'plr-ui-lag=1',b'native-metal: failure'):
    assert marker in plugin,marker
assert b'_tu_darwin_frame_diagnostic' in entries[bundle+'libvulkan_freedreno.dylib']
assert b'PLR ifname v1' in entries['input-bin/ace6t-wifi-dhcp']
for marker in (b'PLR graphic v1 sample=',b'PLR LCS v2 sample=',b'PLR icons v1 sample=',b'--ui-probe'):
    assert marker in entries['input-bin/ace6t-touch-state'],marker
jobs=plistlib.loads(entries['xpc/launchd.plist'])['LaunchDaemons']
job=jobs['/System/Library/LaunchDaemons/org.unixnu.fuxi.logdump.plist']
assert job['RunAtLoad'] and job['ProgramArguments']==['/usr/bin/fuxi-logdump']
if b'FXUI v3 src=' in log:
    assert job['KeepAlive'] is True and job['EnablePressuredExit'] is False
    assert job['EnableTransactions'] is False and job['ThrottleInterval']==15
else:
    assert job['KeepAlive']=={'SuccessfulExit':False}
prior='9cd56ad020ba9e18'
assert (folder.parent/'pending').read_text().strip()==prior
assert sha(folder.parent/prior/'boot.img')=='b50970f7bc14c9c42a2fb094fe6e79ce3a86a12d238b05c6acea36417a7e7cfa'
info.update(bound_source_sha256=bound,barriers=barriers,kernel_markers=len(kernel_markers),
            capture_profile='plr-local-ui-v1',prior_pending=prior,local_raw=True,ui_symbols=sorted(actual_names),
            local_limit_bytes=xnuusb.LOCAL_UI_LIMIT,default_capture_seconds=xnuusb.DEFAULT_CAPTURE_SECONDS,
            unstripped_sha256=sha(unstripped))
print(json.dumps(info,indent=2,sort_keys=True))
