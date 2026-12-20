# SPDX-License-Identifier: BSD-2-Clause-Patent
"""PLR110 offline build receipt for the actual relocatable DarwinBoot driver."""
import hashlib
import json
import os
from pathlib import Path
import shlex
import struct
import tempfile

D=Path(__file__).resolve().parent
ROOT=D.parents[1]
OUT=D/'link/out'
RECEIPT=OUT/'plr-loader.json'
DRIVER=OUT/'DarwinBoot.fw.efi'
GUID='1b64af87-8415-4b57-9b16-680d70913b9f'
OBJECTS=('DarwinBoot-PLR','PlrBoot','PlrEfi','PlrReserve','PlrStream','PlrTree','PlrMedia','Digest','PlrReceipt')
WINDOWS=((0x81d00000,0x200000),(0x84a00000,0x5100000),(0x89b00000,0xe80000),(0x8aa00000,0xd800000),
         (0x99500000,0x80000),(0x99580000,0x10000),(0x99590000,0xa000),(0x9959a000,0x2000))
SPANS=b''.join(struct.pack('<II',*w) for w in WINDOWS)

def require(ok,reason):
    if not ok: raise ValueError('PLR110 loader: '+reason)

def digest(data):
    return hashlib.sha256(data).hexdigest()

def dep_paths(dep):
    # Only local project / pinned paths are admitted. Do not archive a host's
    # absolute include search paths. -MMD excludes compiler system headers.
    name,sep,files=dep.read_text().replace('\\\n',' ').partition(':')
    require(sep and name and files.strip(), 'empty dependency file '+dep.name)
    return [(ROOT/Path(os.path.normpath(s))).relative_to(ROOT) for s in shlex.split(files)]

def verify_driver(data,local):
    require(local in (True,False) and type(local) is bool,'missing diagnostic mode')
    require(len(data)>=256 and data[:2]==b'MZ','invalid driver')
    pe=struct.unpack_from('<I',data,0x3c)[0]
    require(data[pe:pe+6]==b'PE\0\0\x64\xaa','not an ARM64 EFI image')
    require(data.count(b'AudioPdHeap\0')==1,'audio reservation code absent or duplicated')
    require(data.count(SPANS)==int(local),'radio descriptor table / profile mismatch')
    return dict(sha256=digest(data),bytes=len(data),local_diag=local,audio_property=True,
                radio_spans=len(WINDOWS) if local else 0)

def verify_firmware(fd,audit,driver,expected_fv=None):
    # Unpack the compressed FV actually going into the boot image. Looking
    # only at Build/FVMAIN.Fv allowed a stale FD or a stale EFI to pass.
    require(len(fd)==0x300000,'invalid FD length')
    fv,=audit.volumes(fd,1)
    if expected_fv is not None: require(fv==expected_fv,'FD contains a different FV')
    matches=[(g,n,p.get(0x10)) for g,n,p in audit.files(fv) if g==GUID or n=='DarwinBoot']
    require(len(matches)==1 and matches[0][:2]==(GUID,'DarwinBoot'),'driver identity/count')
    actual=matches[0][2]
    require(actual==driver and fv.count(driver)==1,'EFI and FD differ')
    return dict(guid=GUID,fd_sha256=digest(fd),fv_sha256=digest(fv),driver_sha256=digest(actual))

def current(local):
    inputs={Path(n) for n in (
        'work/full74/loader.sh','work/full74/darwin.py','work/full74/plrloader.py',
        'work/full74/cable.py','work/full74/PlrUsbWait.h','work/full74/link/build.sh',
        'work/full74/link/config.py','work/full74/link/out/inputs.sha256',
        'work/full74/link/out/DarwinBoot.efi','work/fw-d74/out/DarwinBoot-PLR.c',
        'work/fw-link74/build.sh','work/fw-link74/config.py','work/fw-d74/PlrMedia.c',
        'work/fw-d74/cable/CableRead.inc','work/fw-d74/PlrBoot.h',
        'work/plr-cable/PlrCable.c','work/plr-cable/PlrCable.h',
        'port-full74/device/patches/plr-darwin-audio.patch',
        'work/ios18/ci/package/UniXNUPkg/UniXNUPkg.dec','work/ios18/ci/package/UniXNUPkg/UniXNUPkg.dsc')}
    rows=(OUT/'inputs.sha256').read_text().splitlines()
    expected=[Path('work/full74/fw/obj',n+'.obj') for n in OBJECTS]
    linked=[]
    for line in rows:
        sha,name=line.split('  ',1)
        path=Path(name)
        require(not path.is_absolute() and '..' not in path.parts,'non-project link input')
        require(sha==digest((ROOT/path).read_bytes()),'stale link input '+name)
        inputs.add(path)
        if path.suffix=='.obj': linked.append(path)
        elif path.suffix in ('.c','.S'):
            obj=OUT/(path.stem+'.obj')
            inputs.add(obj.relative_to(ROOT))
            inputs.update(dep_paths(obj.with_suffix('.obj.d')))
    require(expected==linked,'incomplete board objects')
    for obj in expected:
        inputs.update(dep_paths((ROOT/obj).with_suffix('.d')))
    require((Path('port-full74/device/package/PlrRadioMap.h') in inputs)==local,
            'wrong diagnostics build inputs')
    hashes={str(p):digest((ROOT/p).read_bytes()) for p in sorted(inputs)}
    data=DRIVER.read_bytes()
    require((D/'uefi/mu/Binaries/macan'/DRIVER.name).read_bytes()==data,'Mu binary copy is stale')
    return dict(version=1,driver=verify_driver(data,local),objects=len(linked),inputs=hashes)

def check(payload):
    local=payload.get('gpuaddon_checks',{}).get('local_ui',False)
    require(type(local) is bool,'invalid local_ui')
    state=current(local)
    require(json.loads(RECEIPT.read_bytes())==state,'inputs changed, rebuild loader.sh then Mu')
    return state

def encode(state):
    return (json.dumps(state,sort_keys=True,indent=2)+'\n').encode()

if __name__=='__main__':
    os.umask(0o077)
    mode=os.environ.get('PLR_LOCAL_DIAG','0')
    require(mode in ('0','1'),'PLR_LOCAL_DIAG must be 0 or 1')
    state=current(mode=='1')
    with tempfile.NamedTemporaryFile(dir=OUT,delete=False) as f:
        f.write(encode(state))
    os.replace(f.name,RECEIPT)
    print('DarwinBoot build inputs',len(state['inputs']),state['driver'])
