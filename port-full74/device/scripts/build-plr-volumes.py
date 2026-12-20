"""Bind both read-only volumes and sparse Data beneath the loaded storage family."""
from plr_build import *
a=BoardArchive('PlrVolumes','plr-volumes')
host=project/'work/board/ramroot/host/vendor'
src=project/'src'
driver=project/'work/island/driver'
data_core=sha(driver/'PlrVolatileCore.hpp')
assert data_core=='3c07555214a8041460bbcef3ea2e1a08538a8d424838a788fe73ae9c4c5c2493'
vr=host/'VerifiedRoot'
a.includes += [vr,host/'RamBlock',host/'ShengUfs',src/'ramroot',project/'work/root-src',src/'iokit',driver,src/'staging',src/'volumes',project/'work/full74/fw',project/'work/volume-owner']
a.compile(project/'work/full74/fw/PlrReceipt.c',extra=('-DPLR_RECEIPT_READER_ONLY',))
caller=project/'work/volume-owner/caller'
a.includes += [caller]
a.compile(kit/'PlrCarveCheck.c')
a.compile(driver/'PlrVolumeMap.c')
a.compile(caller/'PlrVolumePages.c')
a.compile(caller/'PlrVolumeCaller.cpp')
board=project/'work/volume-owner/board'
a.includes += [board]
a.compile(board/'PlrBoardOwner.cpp')
for source,tail,dest,expected in [
 (src/'iokit/PlrReadOnly.cpp','plr_publish_pair','ReadOnlyBody.inc','989e243d28004a96be0c801d7c0f3ff48c7b2f6f78df09fff0f5c589b25dc830'),
 (driver/'PlrVolatileData.cpp','plr_publish_volatile_data','DataBody.inc','d99e8a9b4c397982c80becc226303e60d49c7c06f431296d9ebc6e0701bf9bf2')]:
    assert sha(source)==expected
    body=source.read_text().split('\nIOReturn '+tail+'(')
    assert len(body)==2 and 'registerService(' not in body[0]
    (a.out/dest).write_text(body[0])
storage=tree/'refer/IOStorageFamily'
base=a.out/'IOBlockStorageDevice.cpp'
code=(storage/base.name).read_text()
macro='OSDefineMetaClassAndAbstractStructors(IOBlockStorageDevice,IOService)'
assert code.count(macro)==1
base.write_text(code.replace(macro,'''
extern "C" const OSMetaClass *plr_storage_parent();
OSDefineMetaClassWithInit(IOBlockStorageDevice, IOService, )
IOBlockStorageDevice::MetaClass::MetaClass()
    : OSMetaClass("PlrBlockStorageDevice", plr_storage_parent(), sizeof(IOBlockStorageDevice)) {}
OSDefineAbstractStructors(IOBlockStorageDevice, IOService)
OSDefineOperatorMethods(IOBlockStorageDevice)
'''))
parent=a.compile(base,late=True)
children=a.compile(src/'volumes/Group.cpp',late=True)
slots=dispatch(parent,'__ZTV20IOBlockStorageDevice')
assert len(slots)==190
for table in ('__ZTV11PlrReadOnly','__ZTV15PlrVolatileData'):
    child=dispatch(children,table)
    assert [v for n,v in child]==[v for n,v in slots] and not any('pure_virtual' in n for n,v in child)
for f in [kit/'PlrVolumeProvider.cpp',src/'ramroot/plr.c',src/'ramroot/decoder.c',project/'work/island/host/plans.c',vr/'verified_root.c',tree/'kits/VerifiedRoot/adapters/xnu_crypto.c']:
    a.compile(f)
# Use the official arm64e object (nuwa's delayed registration model). The
# original init section must not publish a client before Data validation.
state=tree/'drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp'
assert sha(state)=='5aaeb4fd7ca07058a5a146466ecd3770f8fb983d3336f70e17a7771aecccd37c'
original=tree/'build/apple-key-store-state/NativeKeyStoreEvents.o'
a.objects.append(late_object(state,original,a.out))
a.compile(kit/'PlrRamState.cpp')
a.compile(kit/'PlrBootSample.c')
a.archive(virtual_methods_each=len(slots),order=['SystemOS','Data','OS'],state_source=sha(state),state_object=sha(original),
          data_core=data_core)
