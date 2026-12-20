#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
from pathlib import Path
import argparse,sys,subprocess as sp,runpy,tempfile,re
if not __debug__:raise SystemExit('assertions required')
a=argparse.ArgumentParser()
a.add_argument('--local',action='store_true')
args=a.parse_args()
here=Path(__file__).resolve().parent
root=here.parents[2]
dev=root/'port-full74/device'
pkg=dev/'package'
fixture=(here.parent/'r63/test-wifi-sc.c').read_text().split('#define dlsym')[0]
with tempfile.TemporaryDirectory() as tmp:
    folder=Path(tmp)
    if args.local:
        sys.path.insert(0,str(dev/'scripts'))
        from plr_station import adapt_registration
        raw=(root/'work/board/pinned/UniXNU-ace6t-ios27/board/package/Ace6tWifiConfig.c').read_bytes()
        pinned=raw.decode()
        legacy=pinned[pinned.index('    CFIndex count=CFDictionaryGetCount(services);'):pinned.index('    if(!service){')]
        fixture+="""
#define PLR_PINNED
static CFStringRef legacy_choose(CFDictionaryRef services,CFStringRef station_name){
    CFStringRef service=NULL;
""" +legacy.replace('CFSTR("en0")','station_name')+'    return service;\n}\n'
        adapted=adapt_registration(raw)
        (folder/'Ace6tWifiService.inc').write_text(adapted)
        sdk=sp.check_output(['xcrun','--sdk','iphoneos','--show-sdk-path'],text=True).strip()
        sp.run(['xcrun','clang','-target','arm64e-apple-ios18.6','-isysroot',sdk,'-O2','-fstack-protector-strong',
                '-I',folder,'-I',pkg,'-Wall','-Wextra','-Werror',pkg/'PlrWifiConfig.c',
                '-framework','CoreFoundation','-o',folder/'helper'],check=True)
        api=runpy.run_path(str(root/'tools/check-plr-bridge.py'))
        vol=api['APFSVolume'](str(api['IMAGES']/'SystemOS.raw.dmg'))
        try:
            cache=api['Cache'](vol)
            path,=[p for p in cache.images if p.endswith('/SystemConfiguration')]
            syms=cache.library(path)[1]
            source=adapted+(pkg/'PlrStationRenew.h').read_text()+(pkg/'PlrWifiConfig.c').read_text()
            required=set(re.findall(r'\b(?:SC[A-Z]|DHCPInfo)[A-Za-z0-9_]+',source))
            raw=(folder/'helper').read_bytes()
            required={n for n in required if n.encode()+b'\0' in raw}
            assert {'SCNetworkSetGetServiceOrder','SCNetworkInterfaceForceConfigurationRefresh','DHCPInfoGetOptionData'} <=required
            assert len(required)>=29 and all('_'+name in syms for name in required), (len(required),required-set(x[1:] for x in syms))
            print('PASS 22G100 SystemConfiguration exports',len(required),'arm64e helper linked, pinned A/B enabled')
        finally:vol.close()
    (folder/'fixture.inc').write_text(fixture)
    src=(pkg/'PlrWifiConfig.c').read_text()
    (folder/'routes.inc').write_text(src[src.index('struct PlrRoute {'):src.index('static int station_routes(')])
    (folder/'apply.inc').write_text(src[src.index('static int plr_reapply('):src.index('// A service registration')])
    sp.run(['xcrun','clang','-std=gnu11','-Wall','-Wextra','-Werror','-O1','-I',pkg,'-I',folder,
            '-fsanitize=address,undefined','-fno-sanitize-recover=all',here/'test-station.c',
            '-framework','CoreFoundation','-o',folder/'test'],check=True)
    sp.run([folder/'test'],check=True)
