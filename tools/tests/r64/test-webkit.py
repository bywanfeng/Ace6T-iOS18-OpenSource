#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline stock presence only. No launch, change to OS policy or network activity."""
from pathlib import Path
from contextlib import closing
from hashlib import sha256
import runpy,struct,plistlib
if not __debug__:raise SystemExit('assertions required')
root=Path(__file__).resolve().parents[3]
api=runpy.run_path(str(root/'tools/check-plr-bridge.py'))
pins={
    'WebContent':(110656,'4a4a6027f099e849cc6786b8b6789342bdda17a9dab17d5238a03e0644286725'),
    'Networking':(92352,'b0eb9d0612152f6b35fcdbf887a05a56a0c5b54d6c100a1bd714ccdd5a484009'),
    'GPU':(126784,'a7340eb3306a483319a6a3f718c8b1b66a658e3e2496b13696fd8e15caa23cb1')
}
with closing(api['APFSVolume'](str(api['IMAGES']/'SystemOS.raw.dmg'))) as vol:
    cache=api['Cache'](vol)
    for role,(size,digest) in pins.items():
        ext='/System/Library/ExtensionKit/Extensions/'+role+'Extension.appex/'
        info=plistlib.loads(vol.read_file(api['inode'](vol,ext+'Info.plist')))
        name='com.apple.WebKit.'+role
        assert info['CFBundleExecutable']==info['CFBundleIdentifier']==name
        assert info['CFBundleVersion']=='8621.3.11.10.3'
        node=api['inode'](vol,ext+name)
        typ,hdr=vol.read_xattrs(node)['com.apple.decmpfs']
        assert typ=='embedded' and struct.unpack_from('<IIQ',hdr)==(0x636d7066,14,size)
        assert sha256(cache.read(node,0,size)).hexdigest()==digest
print('PASS D74AP 22G100 stock SystemOS. All three WebKit extensions present. Runtime launch unverified.')
