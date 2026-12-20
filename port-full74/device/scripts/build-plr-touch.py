"""Create the S3910 transport and the ABI-checked 22G100 HID adapter."""
from plr_build import *
a=BoardArchive('PlrTouch','plr-touch')
ace=project/'work/board/pinned/UniXNU-ace6t-ios27/board/package'
hid=project/'work/hid-path/src'
spi=tree/'drivers/QcomGeniSpi'
smmu=project/'work/board/pinned/ArmSmmu4K'
descriptor=project/'work/board/pinned/ShengHidInput/NativeHidInput.cpp'
for folder,pin in [(smmu,'83969cd874503e65997ff7639f7dcf3d0a92cd17'),(ace,'a92ee1d81f45e6dbebe28abe8bc8429e75587d9c'),(descriptor.parent,'114061452959a547aaa08f9ca5aa54033394ca2f')]:
    assert output('git','-C',folder,'rev-parse','HEAD')==pin
    assert not output('git','-C',folder,'status','--porcelain','--untracked-files=no')
txt=descriptor.read_text()
i=txt.index('#define FINGER_DESC')
j=txt.index('};',i)+2
(a.out/'TouchDescriptor.inc').write_text('// SPDX-License-Identifier: BSD-2-Clause-Patent\n// NativeHidInput contributors. See NativeHidInput.LICENSE\n'+txt[i:j]+'\n#undef FINGER_DESC\n')
(a.out/'NativeHidInput.LICENSE').write_bytes(descriptor.with_name('LICENSE').read_bytes())
sdk=P(output('xcrun','--sdk','macosx','--show-sdk-path'))
kh=sdk/'System/Library/Frameworks/Kernel.framework/Headers'
assert sha(kh/'IOKit/hid/IOHIDDevice.h')=='4d9e4c4b63a0cf875c5e7c66dc07a91540dbbe64fcd58c81ed0acd0036754554'
a.includes += [ace,hid,spi,smmu]
dev=a.compile(kit/'PlrTouchDevice.cpp',['-idirafter',str(kh)],late=True)
a.compile(kit/'PlrButtons.cpp',['-idirafter',str(kh)])
a.compile(ace/'S3910.c')
a.compile(spi/'GeniSpi.c')
from plr_usblog import build_log
build_log(a)
from plr_spi_board import build_spi_board
build_spi_board(a,ace)
a.compile(kit/'PlrDisplay.cpp',['-O2'])
a.compile(kit/'PlrBattery.cpp',late=True)
a.compile(kit/'PlrBacklight.cpp',late=True)
a.compile(kit/'PlrFlash.cpp')
a.compile(kit/'PlrCameraService.cpp',late=True)
from plr_a829 import build_gpu
gpu=build_gpu(a)
from plr_peripherals import build_peripherals
peripherals=build_peripherals(a,ace)
a.compile(kit/'PlrCallers.cpp')
a.compile(kit/'PlrScanout.cpp')
a.compile(kit/'PlrDisplayOwner.cpp')
a.compile(kit/'PlrGopPublisher.cpp')
live=a.compile(kit/'PlrLiveDisplay.cpp')
bridge=a.compile(kit/'PlrPanelBridge.cpp')
assert '__ZTV14PlrPanelBridge' in output('nm','-gUj',bridge).splitlines()
assert '_PE_current_console' in output('nm','-uj',bridge).splitlines()
live_calls=output('nm','-uj',live).splitlines()
assert all(any(n in sym for sym in live_calls) for n in ('publishPanel','offerFrame'))
surface=a.compile(kit/'PlrSurface.cpp')
for part in ('Context','Program','Streams','Live','Audit','TableMemory','Mmio'):
    a.compile(smmu/('ArmSmmu4K'+part+'.c'))
(a.out/'ArmSmmu4K.LICENSE').write_bytes((smmu/'LICENSE').read_bytes())
a.compile(kit/'PlrGpiDma.cpp')
a.compile(kit/'PlrGpi.cpp')
a.compile(kit/'PlrGpiService.cpp')
a.compile(kit/'PlrSpiProvider.cpp')
a.compile(kit/'PlrTouchTransport.cpp')
# UniXNU fileset layout relocates each symbol.original branch after placement.
fixture=project/'work/island/hid-device-22G100-d74ap.json'
assert sha(fixture)=='6b0279f8d55e24d3f0f9d8433edbbfd2c9992f505086411d3fb0380942f564fe'
ref=json.loads(fixture.read_text())
assert sha(project/'packages/d74ap/ipsw/22G100/kernelcache.decompressed')==ref['kernelcache_sha256']
assert int(ref['collection_slide'],16)==0 and int(ref['instance_size'],16)==208
compiled=dispatch(dev,'__ZTV14PlrTouchDevice')
btn_compiled=dispatch(dev,'__ZTV15PlrButtonDevice')
assert len(compiled)==len(ref['slots'])==207
assert len(btn_compiled)==len(ref['slots'])==207
need={n for n in output('nm','-uj',dev).splitlines() if '11IOHIDDevice' in n}
bindings={k:int(v,16) for k,v in ref['bindings'].items() if k in need}
for table in (compiled,btn_compiled):
    for index,((sym,attr),(target,div)) in enumerate(zip(table,ref['slots'])):
        assert attr==(1,0,int(div,16),1) and 'pure_virtual' not in sym
        if sym in need:
            assert index!=180 and bindings.setdefault(sym,int(target,16))==int(target,16)
assert set(bindings)==need and len(need)==52
display_fixture=fixture.with_name('legacy-display-22G100-d74ap.json')
assert sha(display_fixture)=='090f9fe8b03323c650d856f457f9cb6888a38a6f493ec47be5c4ea4f5ea8b753'
display_ref=json.loads(display_fixture.read_text())
assert display_ref['kernelcache_sha256']==ref['kernelcache_sha256'] and int(display_ref['collection_slide'],16)==0
getters={'_native_legacy_surface_'+n for n in ('width','height','stride','allocation','format','planes','descriptor')}
assert {n for n in output('nm','-uj',surface).splitlines() if n.startswith('_native_legacy_')}==getters
surface_bindings={n:int(display_ref['bindings'][n],16) for n in getters}
assert len(set(surface_bindings.values()))==7 and set(bindings).isdisjoint(surface_bindings)
from plr_legacy import prepare_legacy
legacy=prepare_legacy(a,display_ref)
assert all(legacy[n]==surface_bindings[n] for n in getters)
legacy_bindings={k:v for k,v in legacy.items() if k not in getters}
assert len(legacy_bindings)==198 and set(legacy_bindings).isdisjoint(bindings)
from plr_accel import build_accel
accel=build_accel(a,ref['kernelcache_sha256'])
accel_imports={n:int(v,16) for n,v in accel['imports'].items()}
text='.text\n.p2align 2\n'
addresses=''
for name,addr in sorted((bindings|surface_bindings|legacy_bindings|accel_imports).items()):
    if name in ('__ZN15IOAcceleratorES10gMetaClassE','__ZN11IOHIDDevice10gMetaClassE','__ZTV11IOHIDDevice','__ZN25IOMobileFramebufferLegacy10gMetaClassE','__ZTV25IOMobileFramebufferLegacy'):
        addresses+=f'.globl {name}\n.set {name}, {addr:#x}\n'
    else:
        addresses+=f'.globl {name}.original\n.set {name}.original, {addr:#x}\n'
        text+=f'.globl {name}\n{name}:\n bti c\n b {name}.original\n'
for stem,body in [('PlrHidCalls',text),('PlrHidAddresses',addresses)]:
    src=a.out/(stem+'.S')
    src.write_text(body)
    target=src.with_suffix('.o')
    sp.run(['xcrun','clang','-target',TRIPLE,'-mkernel','-isysroot','/','-c',src,'-o',target],check=True)
    a.objects.append(target)
a.archive(gpu=gpu,peripherals=peripherals,accel=accel,legacy_bindings={n:hex(v) for n,v in sorted(legacy_bindings.items())},display_slots=368,surface_bindings={n:hex(v) for n,v in sorted(surface_bindings.items())},virtual_methods=len(compiled),cache=ref['kernelcache_sha256'],bindings={n:hex(v) for n,v in bindings.items()})
