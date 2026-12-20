"""Verify real link inputs, target ABI and the regenerated hardware description."""
from pathlib import Path
import hashlib,hmac,json,struct,subprocess as sp,sys,tomllib
port=Path(__file__).resolve().parent
root=port.parent
if not __debug__:raise SystemExit('Assertions are required')
def read(f):return json.loads(f.read_text())
def sha(f):return hashlib.sha256(f.read_bytes()).hexdigest()
def cmd(*args):return sp.check_output(args,text=True).strip()
ctx=read(port/'resolved.json')
out=Path(ctx['output'])
tree=out/'tree'
obj=tree/'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837'
native=obj/'mach.development.bcm2837.unstripped.noctf'
profile=port/'UniXNU/profiles/os/ios-18.6.2-22G100/profile.toml'
patches=read(out/'xnu-inputs.json')
assert patches['commit']==tomllib.loads(profile.read_text())['os']['xnu_revision']
series=(port/'device/patches/xnu/series').read_text().splitlines()
assert [Path(v['path']).name for v in patches['patches']]==series
for v in patches['patches']:assert sha(Path(v['path']))==v['sha256']
flags=(obj/'.LDFLAGS').read_text()+' '+(obj/'mach.development.bcm2837.link/mach.development.bcm2837.linkarchives').read_text()
data=native.read_bytes()
m,c,t,k,n=struct.unpack_from('<5I',data)
assert (m,c,t,k)==(0xfeedfacf,0x100000c,0xc0000002,2)
at=32
commands={}
for i in range(n):
    key,size=struct.unpack_from('<II',data,at)
    commands[key]=data[at:at+size]
    at+=size
assert struct.unpack_from('<II',commands[0x32],8)==(2,0x120600)
for i in [0x80000034,0x1e]:assert struct.unpack_from('<I',commands[i],12)[0]>0
assert not cmd('nm','-uj',native)
seal=read(Path(str(native)+'.crypto-hmac.json'))
assert seal['kernel_sha256']==sha(native) and not seal['runtime_selftests_executed']
assert seal['static_if_sites_prepatched']>0
start=int(seal['code_file_offset'],16)
integrity=int(seal['hmac_file_offset'],16)
assert hmac.digest(b'\0',data[start:start+seal['code_bytes']],'sha256')==data[integrity:integrity+32]==bytes.fromhex(seal['hmac_sha256'])
assert sha(port/'const-pages.patch')==read(port/'inputs.json')['const_pages_sha256']
assert sha(port/'arm-io.patch')==read(port/'inputs.json')['adt_exporter_patch']
assert sha(port/'hid-data.patch')==read(port/'inputs.json')['plr_hid_patch']
assert '-undefined' not in flags and 'dynamic_lookup' not in flags
syms=set(cmd('nm','-j',native).splitlines())
assert {'_plr_start_ram_state','_native_aks_state_enabled','_native_keyevents_allocate',
        '__GLOBAL__sub_I_NativeKeyStoreEvents.cpp','_plr_boot_name'} <= syms
assert read(port/'inputs.json')['driver:AppleKeyStoreState']['commit']=='309cf58559f4671cc8541c9375440801a698c671'
smp=read(port/'inputs.json')['plr_smp']
assert sha(tree/'drivers/ArmCpu/ArmCpu.cpp')==smp['source']
assert {'_armcpu_spi_ipi_snapshot','_armcpu_cpu_init_completed','_armcpu_core_sgi','_plr_smp_report'}<=syms
assert 'plr-ace6t-amp.patch' in series and 'plr-smp-topology.patch' in series
classes=['ShengPlatformPower' ,'ArmCpu','ArmDTPlatform','PlrVolumeProvider','PlrReadOnly','PlrVolatileData','PlrTouchTransport','PlrTouchDevice','PlrSpiProvider','PlrBoardVolumeOwner']
for item in ('PlrFramePort','PlrScanout','NativeLegacyDisplay','PlrDisplayOwner','PlrGopPublisher','PlrLiveDisplay','PlrPanelBridge'):
    if item not in classes:classes.append(item)
for tag in ('createScanout','submitCpuFrame','submitCpuSurface','submitLegacyCpu','startLegacy','copyActiveScanout'):
    assert any(tag in name for name in syms),tag
for name in classes:
    assert '__ZTV'+str(len(name))+name in syms,name
for name in ['_s3910_start','_s3910_poll','_geni_spi_transfer','_plr_OS','_plr_SystemOS','_ace6t_publish_physical_touch','_arm64_platform_sleep_hook','_source_pthread_bootstrap','_source_corecrypto14_bootstrap','_source_corecrypto14_start_once','_corecrypto_kext_start']:
    assert name in syms,name
for tag in ['plr_publish_group','plr_supply_volumes','plr_supply_touch','plr_present_frame','plr_mount_source','plr_console_geometry']:
    assert any(tag in name for name in syms),tag
assert not any('plr_publish_pair' in name or 'plr_publish_volatile_data' in name for name in syms)
for name in ('PlrVolumeProvider','PlrDisplayOwner','PlrLiveDisplay','PlrTouchTransport','PlrSpiProvider','ArmDTPlatform','ArmCpu'):
    assert ("'IOClass'         = "+name+";").encode() in data
archives={}
for folder,name in [('plr-volumes','PlrVolumes'),('plr-touch','PlrTouch'),('sheng-platform-power','ShengPlatformPower')]:
    d=tree/'build'/folder
    report=read(d/'build.json')
    archive=d/('lib'+name+'.a')
    assert '-force_load,'+str(archive) in flags
    assert sha(archive)==report['archive']
    for f,digest in report['objects'].items():
        assert sha(d/f)==digest and struct.unpack_from('<I',(d/f).read_bytes(),8)[0]==0xc0000002
    for r in report['records']:
        assert sha(Path(r['source']))==r['sha256'] and sha(Path(r['recipe']))==r['record_sha256']
    archives[name]=dict(sha256=sha(archive),members=list(report['objects']))
hid=read(tree/'build/plr-touch/build.json')['checks']
assert hid['virtual_methods']==207 and len(hid['bindings'])==52
assert read(tree/'build/plr-volumes/build.json')['checks']['virtual_methods_each']==190
ram=read(tree/'build/plr-volumes/build.json')['checks']
assert sha(tree/'drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp')==ram['state_source']
assert sha(tree/'build/apple-key-store-state/NativeKeyStoreEvents.o')==ram['state_object']
assert 'NativeKeyStoreEvents.late.o' in archives['PlrVolumes']['members']
expected={sym for sym in hid['bindings'] if sym not in ('__ZN11IOHIDDevice10gMetaClassE','__ZTV11IOHIDDevice')}
getters={'_native_legacy_surface_'+n for n in ('width','height','stride','allocation','format','planes','descriptor')}
fixture=root/'work/island/legacy-display-22G100-d74ap.json'
assert sha(fixture)=='090f9fe8b03323c650d856f457f9cb6888a38a6f493ec47be5c4ea4f5ea8b753'
assert hid['surface_bindings']=={n:read(fixture)['bindings'][n] for n in getters}
legacy=hid['legacy_bindings']
assert len(legacy)==198 and hid['display_slots']==368
assert not (set(legacy)&(set(hid['bindings'])|getters))
legacy_data={'__ZTV25IOMobileFramebufferLegacy','__ZN25IOMobileFramebufferLegacy10gMetaClassE'}
assert legacy_data<=set(legacy)
display_ref=read(fixture)
display_object=tree/'build/plr-touch/NativeLegacyDisplay.o'
sys.path.insert(0,str(root/'scripts'))
from macho_methods import dispatch
display_slots=dispatch(display_object,'__ZTV19NativeLegacyDisplay')
assert len(display_slots)==len(display_ref['slots'])==368
allowed=dict(display_ref['bindings'])
for index,((symbol,attrs),(target,disc)) in enumerate(zip(display_slots,display_ref['slots'])):
    assert attrs==(1,0,int(disc,16),1) and 'pure_virtual' not in symbol
    if target==display_ref['pure_target']:
        assert symbol.startswith(('__ZN19NativeLegacyDisplay','__ZNK19NativeLegacyDisplay'))
    if '25IOMobileFramebufferLegacy' in symbol:
        assert allowed.setdefault(symbol,target)==target
assert all(allowed[n]==value for n,value in legacy.items())
assert '__GLOBAL__sub_I_NativeLegacyDisplay.cpp' in syms
power=read(tree/'build/sheng-platform-power/build.json')['checks']
power_ref=root/'work/full74/evidence/pmgr-122817/d74ap.json'
assert power['cache']==hid['cache'] and power['abi']==sha(power_ref)
power_abi=read(power_ref)
assert power_abi['imports']==power['imports'] and power['virtual_methods']==350
assert '_sheng_pmgr_run' in syms and '__GLOBAL__sub_I_ShengPlatformPower.cpp' in syms
power_slots=dispatch(tree/'build/sheng-platform-power/ShengPlatformPower.late.o','__ZTV18ShengPlatformPower')
assert len(power_slots)==len(power_abi['slots'])==350
for (name,meta),disc in zip(power_slots,power_abi['slots']):
    assert meta==(1,0,disc,1) and 'pure_virtual' not in name
power_meta='__ZN9ApplePMGR10gMetaClassE'
power_functions=set(power['imports'])-{power_meta}
assert len(power_functions)==4
expected |= power_functions
watchdog=power['watchdog']
assert watchdog==read(root/'work/full74/evidence/watchdog-081645/provider.json')
assert watchdog['kernelcache']==hid['cache']
assert {'_plr_watchdog_run','_plr_watchdog_summary','_plr_watchdog_result','__GLOBAL__sub_I_PlrWatchdog.cpp','_plr_replay_stop','_plr_record_service_exit'}<=syms
wd_slots=dispatch(tree/'build/sheng-platform-power/PlrWatchdog.late.o','__ZTV16PlrWatchdogClock')
assert len(wd_slots)==len(watchdog['slots'])==178
for (name,meta),disc in zip(wd_slots,watchdog['slots']):
    assert meta==(1,0,disc,1) and 'pure_virtual' not in name
wd_meta='__ZN16AppleARMIODevice10gMetaClassE'
wd_functions=set(watchdog['imports'])-{wd_meta}
expected |= wd_functions
aes=power['aes']
aes_meta='__ZN16IOAESAccelerator10gMetaClassE'
aes_functions=set(aes['imports'])-{aes_meta}
assert len(aes_functions)==10 and aes['slots']==181
assert {'_sheng_software_aes_probe','_native_aes_kat_status','_native_aes_interface_status',
        '_native_aes_registered','__GLOBAL__sub_I_NativeAES.cpp','__ZTV9NativeAES'}<=syms
assert {'NativeAES.late.o','SoftwareAesProbe.o'}<=set(archives['ShengPlatformPower']['members'])
assert sha(tree/'build/sheng-platform-power/NativeAES.cpp')==aes['source']
assert sha(tree/'drivers/SoftwareAES/OriginalAESABI.h')==aes['header']
assert sha(root/'work/ios18/nuwa-locked/package/SoftwareAesProbe.cpp')==aes['probe']
accel=hid['accel']
gpu=hid['gpu']
assert gpu['rev']==read(port/'inputs.json')['plr_smp']['board']
assert all(sha(root/'device/gpu'/n)==v for n,v in gpu['firmware'].items())
assert all(sha(tree/'build/plr-touch/plr-a829'/n)==v for n,v in gpu['source'].items())
assert {'_plr_gpu_start','_ace6t_a829_runtime_submit','_ace6t_a829_gpu_survey','_ace6t_a829_gmu_ddr'}<=syms
wifi_start='__Z20ace6t_wifi_net_startPKhjj'
assert {'__Z22ace6t_pmic_power_startv','_ace6t_adsp_probe',wifi_start,'_ace6t_audio_publish','_native_legacy_retired_frames','_native_ram_block_gpu_addon'}<=syms
# The WPSS probe now passes the negotiated scan capacity. Check the actual
# caller and provider as well as the final kernel, excluding stale objects.
for member,mode in [('Ace6tWifiProbe.o','-uj'),('Ace6tWifiNet.late.o','-gj')]:
    symbols=cmd('nm',mode,tree/'build/plr-touch'/member).splitlines()
    assert {s for s in symbols if s.startswith('__Z20ace6t_wifi_net_start')}=={wifi_start},member
assert '__Z20ace6t_wifi_net_startPKhj' not in syms
assert {'Ace6tA829Firmware.o','ArmSmmu4K.o','Ace6tA829GpuSurvey.o','Ace6tA829GmuDdr.o','Sm8750Scm.o','PlrA829.o'}<=set(archives['PlrTouch']['members'])
assert any('plr_gpu_scale' in name for name in syms)
assert {'_plr_battery_probe','_plr_backlight_probe','_plr_camera_probe'} <= syms
assert {'PlrBacklight.late.o','PlrFlash.o','PlrCameraService.late.o','PlrMotionHid.late.o',
        'PlrMotion.o','QcomQrtr.o','Ace6tWifiNet.late.o'} <= set(archives['PlrTouch']['members'])
for name,digest in hid['peripherals']['adapted'].items():
    assert sha(tree/'build/plr-touch/plr-peripherals'/name)==digest,name
accel_meta='__ZN15IOAcceleratorES10gMetaClassE' 
accel_functions=set(accel['imports'])-{accel_meta}
assert len(accel_functions)==2 and accel['slots']==168
assert {'_plr_cpu_display_publish','_native_offline_accelerator_allocate',
        '__GLOBAL__sub_I_NativeOfflineAccelerator.cpp','__ZTV24NativeOfflineAccelerator'}<=syms
assert {'NativeOfflineAccelerator.late.o','PlrCpuDisplay.o'}<=set(archives['PlrTouch']['members'])
assert sha(root/'work/ios18/AdrenoMetal-bfb49d4/OriginalAcceleratorABI.h')==accel['header']
expected |= aes_functions | accel_functions
plr_imports=hid['bindings']|hid['surface_bindings']|legacy|power['imports']|watchdog['imports']|aes['imports']|accel['imports']
expected |= getters | (set(legacy)-legacy_data)
display_functions=set(legacy)-legacy_data
surface_functions={n for n in expected if n.startswith('_native_legacy_surface_')}
assert len(surface_functions)==9 and len(display_functions-getters-surface_functions)==194
assert all(sym+'.original' in syms for sym in expected)
# Decode generated ADT independently. Translate bus offsets back to physical spans.
adt=(port/'plr110.adt').read_bytes()
nodes={}
def parse(offset,path):
    count,children=struct.unpack_from('<II',adt,offset)
    offset+=8
    props={}
    for i in range(count):
        key,size=struct.unpack_from('<32sI',adt,offset)
        offset+=36
        key=key.rstrip(b'\0').decode()
        assert key not in props and offset+size<=len(adt)
        props[key]=adt[offset:offset+size]
        offset+=(size+3)&~3
    path+='/'+props['name'].rstrip(b'\0').decode()
    assert path not in nodes
    nodes[path]=props
    for i in range(children):offset=parse(offset,path)
    return offset
assert parse(0,'')==len(adt)
assert nodes['/device-tree/defaults']['kern.maxvnodes']==struct.pack('<I',66560)
bus='/device-tree/arm-io'
child,base,size=struct.unpack('<3Q',nodes[bus]['ranges'])
assert child==0 and base!=0 and not any('ufs' in key for key in nodes)
def spans(n):
    out=[]
    for off,length in struct.iter_unpack('<QQ',nodes[bus+'/'+n]['reg']):
        assert length and off+length<=size
        out.append((base+off,length))
    return out
assert spans('plr-touch')==[(0xa90000,0x4000)]
assert spans('intc')==[(0x17000000,0x10000),(0x17080000,0x200000)]
ctrl=nodes[bus+'/intc']
parent=nodes[bus+'/plr-touch']['interrupt-parent']
assert parent==ctrl['AAPL,phandle']==ctrl['phandle'] and struct.unpack('<I',parent)[0]
assert [path for path,props in nodes.items() if props.get('AAPL,phandle')==parent]==[bus+'/intc']
assert ctrl['interrupt-controller']==b'' and struct.unpack('<I',ctrl['#interrupt-cells'])==(3,)
assert struct.unpack('<III',nodes[bus+'/plr-touch']['interrupts'])==(0,0x340,4)
import uuid,plistlib
sys.path.insert(0,str(port/'XnuPrelink'))
from kc_image import Image
executable=Image(data)
all_names=executable.symbols()
spec=tomllib.loads(profile.read_text())['root']
volumes={}
for name in ['OS','SystemOS']:
    at,=[a for a,names in all_names.items() if '_plr_'+name in names]
    length,frames,pieces,ident,digest=struct.unpack('<QII16s32s',executable.read(at,64))
    uid=str(uuid.UUID(bytes=ident)).upper()
    assert uid==spec[name.lower()+'_volume_uuid'] and digest.hex()==spec[name.lower()+'_image_sha256']
    assert frames*131072==length and 0<pieces<=64
    volumes[name]=dict(bytes=length,uuid=uid,pieces=pieces,sha256=digest.hex())
seed=root/'packages/d74ap/data'
template=read(seed/'template.json')
assert not read(root/'work/island/data.json')['includes_personal_files']
assert template['keybags']['kind']=='d' and template['keybags']['mode']==0o40700
assert not any(k.startswith(('keybags/','Keychains/')) for k in template)
assert sha(seed/'data.dbr')=='eef6b60e3e9495c7a9ddc8f22e26b67eee1044ac84f9bc8bd7b98c90e736d4a0'
supers=read(seed/'apfs.json')['checksum_valid_volume_superblocks']
duid,={s['uuid'] for s in supers}
assert all(s['name']=='Data' and s['role']==0 for s in supers)
assert data.count(uuid.UUID(duid).bytes)==1 and bytes.fromhex(sha(seed/'data.dbr')) in data
volumes['Data']=dict(uuid=duid,role=0,sha256_dbr=sha(seed/'data.dbr'),reserved_mib=256)
chosen=nodes['/device-tree/chosen']
assert struct.unpack('<Q',chosen['unique-chip-id'])[0] != 0
assert struct.unpack('<I',chosen['chip-id'])[0]==tomllib.loads(profile.read_text())['ipsw']['chip_id']
assert chosen['plr-volume-reservations']==bytes(4096)
assert nodes['/device-tree/defaults']['pmap-io-ranges']==bytes(40*24)
assert b'plr-volume-reservations\0' in data
assert plistlib.loads(chosen['root-matching'].rstrip(b'\0'),fmt=plistlib.FMT_XML)=={'IOProviderClass':'IOMedia','IOPropertyMatch':{'UUID':volumes['OS']['uuid']}}
assert len(chosen['nvram-proxy-data'])==int.from_bytes(chosen['nvram-bank-size'],'little')==8192
assert struct.unpack('<Q',nodes[bus+'/intc']['redistributor-stride'])==(0x40000,)
cpus=[nodes['/device-tree/cpus/cpu'+str(i)] for i in range(8)]
assert [int.from_bytes(cpu['reg'],'little') for cpu in cpus]==[0,256,512,768,1024,1280,65536,65792]
assert [int.from_bytes(cpu["cluster-type"],"little") for cpu in cpus]==list(b"EEEEEEPP")
assert all(cpu['device_type']==b'cpu\0' for cpu in cpus)
# gDramSize describes the bank. XNU takes the managed size separately from boot_args.
bank=int.from_bytes(chosen['dram-size'],'little')
assert struct.unpack('<Q',chosen['darwinboot-memory-size'])==(4<<30,)
assert 'darwinboot-memory-excluded' not in chosen
assert nodes['/device-tree/chosen/memory-map']['TrustCache']==bytes(16)
assert nodes['/device-tree/chosen/memory-map']['GpuAddon']==bytes(16)
assert nodes['/device-tree/chosen/memory-map']['AudioPdHeap']==bytes(16)
assert nodes['/device-tree/product/camera']['flash']==struct.pack('<I',1)
for camera in ('camera-front','camera-rear'):
    assert nodes[bus+'/isp'][camera]==struct.pack('<I',1)
assert nodes[bus+'/wlan']['device_type']==b'wlan\0'
assert nodes[bus+'/bluetooth']['transport-speed']==struct.pack('<I',3200000)
model=read(root/'work/island/memory.json')
assert bank==5<<30 and model['span_count']==40 and not model['hardware']
assert model['xnu_bytes']==4<<30 and model['remaining']>4<<20
assert model['total']==model['xnu_bytes']+model['reserved']
assert model['pool_bytes']==model['total']+model['remaining']
scenario={'slack':model['remaining']-(4<<20)}
product=nodes['/device-tree/product']
assert nodes['/device-tree']['model']==b'iPhone15,3\0'
assert nodes['/device-tree']['target-type']==b'D74\0'
assert product['thin-bezel']==struct.pack('<I',1)
buttons=nodes['/device-tree/buttons']
assert buttons['compatible']==buttons['device_type']==b'buttons\0'
assert buttons['button-names']==b'volup\0voldown\0hold\0'
assert buttons['home-button-type']==struct.pack('<I',2)
assert nodes['/device-tree/defaults']['sleep-disabled']==struct.pack('<I',1)
assert product['display-corner-radius']==struct.pack('<II',55,1)
for name,value in [('artwork-device-subtype',2796),('island-notch-location',144),('artwork-scale-factor',3)]:
    assert product[name]==struct.pack('<I',value)
assert chosen['display-scale']==struct.pack('<I',3)
assert 'v.xnu.bytes!=(uint64_t(4)<<30)' in (root/'src/volumes/PlrLease.hpp').read_text()
memory=dict(described_bank_bytes=bank,modeled_managed_bytes=4<<30,estimated_slack=scenario['slack'],actual_boot_args_verified=False)
result=dict(volumes=volumes,memory=memory,native=str(native.relative_to(root)),sha256=sha(native),bytes=len(data),undefined=0,classes=classes,
    patches=len(series),native_integrity=seal,archives=archives,expected_pmgr_branches=len(power_functions),expected_hid_branches=len(expected-display_functions-surface_functions-power_functions-wd_functions-aes_functions-accel_functions),expected_accel_branches=len(accel_functions),expected_watchdog_branches=len(wd_functions),expected_aes_branches=len(aes_functions),expected_surface_branches=len(surface_functions),expected_display_branches=len(display_functions-surface_functions),adt=dict(bytes=len(adt),sha256=hashlib.sha256(adt).hexdigest(),touch=spans('plr-touch'),intc=spans('intc')),boot_verified=False)
(port/'native.json').write_text(json.dumps(result,indent=2)+'\n')
print('Native arm64e',len(data),'bytes, 0 undefined, verified classes:',*classes)
print('ADT decoded; GICv3 and touch translations match the PLR110 profile')
