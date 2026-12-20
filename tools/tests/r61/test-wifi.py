#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""22G100 Wi-Fi compatibility and WMI assembly. Local dependencies only. No device I/O."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import runpy
import struct
import subprocess as sp
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
SCRIPTS = ROOT / 'port-full74/device/scripts'


def abi():
    # Only examine the normal request fields and branches of IO80211 in
    # the original system library. Do not mount, extract or run that library.
    v = runpy.run_path(str(SCRIPTS/'plr_apfs_ro.py'))['APFSVolume'](
        ROOT / 'packages/d74ap/ipsw/22G100/SystemOS.raw.dmg')
    try:
        prefix = '/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e.38'
        inode = v.lookup(prefix)[0]
        header = v.read_file_range(inode, 0, 4096)
        assert header[88:104].hex() == '0669710c3b26308d863b4e833c491847'
        off, n = struct.unpack_from('<II', header, 0x138)
        maps = [struct.unpack_from('<QQQ', header, off+i*56) for i in range(n)]

        def word(addr):
            base, size, pos = next(row for row in maps if row[0] <= addr < row[0]+row[1])
            assert addr + 4 <= base + size
            return struct.unpack('<I', v.read_file_range(inode, pos+addr-base, 4))[0]

        def call(at, target):
            assert word(at) == 0x94000000 | (((target-at)//4) & 0x3ffffff)

        def cond(at, target, ne=False):
            assert word(at) == 0x54000000 | ((((target-at)//4) & 0x7ffff) << 5) | int(ne)

        # The multiple-SSID block contains a type 86 constructor. At this
        # call site x27 = 0 -> x1 = 0, so the helper rejects it with -3900
        # before the SET. Test type 86 as a driver fixture only.
        assert word(0x21039acc8) == 0xd280001b and word(0x21039acec) == 0x1400000f
        assert word(0x21039ad4c) == 0xaa1b03e1 and word(0x21039ad50) == 0xaa1703e2
        call(0x21039ad54, 0x210391f08)
        assert word(0x210391f3c) == 0xb4005081 and word(0x21039294c) == 0x1281e760
        assert word(0x21039ad58) == 0x35001e00 and word(0x21039b118) == 0xaa0003f4
        # Apple80211ScanDynamic type, channel count and channel array.
        # Verify both constructors separately from their reachability.
        for at, base, reg, offset in (
            (0x21039ac8c, 24, 8, 0x200), (0x21039ac9c, 24, 24, 0x210),
            (0x21039ac94, 24, 8, 0x214), (0x21039acfc, 27, 25, 0x34),
            (0x21039acf4, 27, 26, 0x44), (0x21039acf8, 27, 9, 0x48)):
            assert word(at) == 0x91000000 | (offset << 10) | (base << 5) | reg
        for at, base, kind, size in ((0x21039adac, 26, 10, 0x1598), (0x21039addc, 24, 86, 0x14e8)):
            assert word(at) == 0x52800028 and word(at+4) == 0xb9000008 | (base << 5)
            assert word(at+8) == 0x5280001a | (kind << 5)
            assert word(at+12) == 0x52800018 | (size << 5)
        assert word(0x21039ae88) == 0x52800168 and word(0x21039aea4) == 0x52811b08  # GET 11, 0x8d8
        assert word(0x21039aef0) == 0x52800188 and word(0x21039aef8) == 0x9b082548  # stride 12
        assert word(0x21039af04) == 0xf9000149 and word(0x21039af0c) == 0xb9000948
        call(0x21039af4c, 0x21038ff30)
        call(0x21039af74, 0x21038ff30)
        assert word(0x21039af80) == word(0x210399c8c) == 0x71000d1f  # type 3 skips wait
        cond(0x21039af84, 0x21039b000)
        cond(0x210399c90, 0x210399d14)
        call(0x21039af90, 0x21039a548)
        call(0x21039b03c, 0x210393138)
        assert word(0x21039b04c) == word(0x210392e60) == word(0x210399dec) == 0x7100151f
        assert word(0x21039b068) == 0x9100054a
        cond(0x21039b074, 0x21039aeec, ne=True)
        print('PASS 22G100 IO80211 dynamic SET 10 loop, type 86 early return, cache, GET 11 and EIO')
    finally:
        v.close()


def exercise(stage, tmp, env, control=False):
    net = (stage/'Ace6tWifiNet.cpp').read_text()
    probe = (stage/'Ace6tWifiProbe.cpp').read_text()

    def part(text, first, end):
        start = text.index(first)
        return text[start:text.index(end, start)]

    # Keep the production scan, cache, power, TLV and beacon code intact.
    # Omit unrelated ioctls and process discovery. The WMI buffer never leaves RAM.
    sections = [
        part(net, 'struct Request {', 'constexpr unsigned long kGet80211'),
        part(net, 'enum RequestType {', 'constexpr unsigned kPowerEvent'),
        part(net, 'struct RadioChannel {', 'struct ChannelList {'),
        part(net, 'constexpr unsigned plrScanReplyBytes', 'struct AssociationLinkEvent'),
        part(net, 'RadioChannel channelFor(', 'int setRequest('),
        'int setRequest(int ifp, const Request &request) {',
        part(net, '    if (request.type == Power) {', 'int getRequest('),
        'bool ace6t_wifi_net_scan_request(Ace6tWifiScanRequest &request) {',
        part(net, '    plrWlanSnapshot();', '/* BUILD123_WIFI_LOCKFREE_SNAPSHOT */'),
        part(probe, 'uint16_t le16(', 'void observeWlanDebug('),
        part(probe, 'void putLittle(', 'struct WlfwTlvWriter'),
        part(probe, 'struct WmiTlvWriter {', 'struct JoinChannel {'),
        'int assemble(const Ace6tWifiScanRequest &filter, unsigned count, uint8_t *command) {',
        '    (void)filter; const auto &frequencies = kAce6tWifiChannels;',
        '    constexpr unsigned scanId=0xa002, requestor=0xa000, vdev=0;',
        '    constexpr unsigned arrayU32=16, arrayByte=17, arrayStruct=18, arrayFixed=19;',
        '    WmiTlvWriter tlv{command};',
        part(probe, '        // Keep the stock scheduling', '        int status = send(startScan,'),
        '    return int(tlv.next - command);',
        '}']
    (tmp/'wifi-scan.inc').write_text('\n'.join(sections))
    (tmp/'libkern').mkdir()
    (tmp/'libkern/libkern.h').write_text('#include <string.h>\n')
    exe = tmp/'wifi-scan'
    sp.run(['xcrun','clang++','-std=c++17','-O1','-Wall','-Wextra','-Werror',
            '-fsanitize=address,undefined','-fno-sanitize-recover=all',
            *(['-DPLR_R60_CONTROL'] if control else []),
            '-I',tmp,'-I',stage,HERE/'test-wifi-scan.cpp','-o',exe],
           env=env, cwd=tmp, check=True)
    sp.run([exe],env=env,cwd=tmp,timeout=30,check=True)


def target(stage, tmp, env, bound):
    build = Path(json.loads((ROOT/'port-full74/resolved.json').read_bytes())['output'])/'tree/build/plr-touch'
    recipe = json.loads((build/'build.json').read_bytes())
    digest = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
    if bound:
        meta = recipe['checks']['peripherals']
        assert meta['sources']['plr_wifi.py'] == digest(SCRIPTS/'plr_wifi.py')
        for name in ('Ace6tWifiNet.cpp','Ace6tWifiNet.h','Ace6tWifiProbe.cpp','WifiScan.h','WifiScanResult.h'):
            assert digest(stage/name) == digest(build/'plr-peripherals'/name) == meta['adapted'][name]
        for name in ('Ace6tWifiNet.late.o','Ace6tWifiProbe.o'):
            assert digest(build/name) == recipe['objects'][name]
        print('PASS production staging and both recorded object digests')
    symbols = []
    for name in ('Ace6tWifiNet.cpp','Ace6tWifiProbe.cpp'):
        record, = [r for r in recipe['records'] if Path(r['source']).name == name]
        args = record['args'].copy()
        assert '--target=arm64e-apple-ios18.6.0' in args and args.count('-o') == 1
        assert not any(s.startswith(('-M','@','-load','-plugin','-save-temps')) for s in args)
        args[0] = sp.check_output(['xcrun','--find','clang'], text=True).strip()
        obj = tmp/(name+'.o')
        args[args.index('-o')+1] = str(obj)
        args[args.index(record['source'])] = str(stage/name)
        result = sp.run(args, cwd=Path(record['recipe']).parent, env=env, capture_output=True)
        if result.returncode:
            raise RuntimeError(result.stderr.decode(errors='replace'))
        assert struct.unpack_from('<4I', obj.read_bytes()) == (0xfeedfacf,0x100000c,0xc0000002,1)
        flags = '-gjU' if not symbols else '-uj'
        names = sp.check_output(['xcrun','nm',flags,obj],text=True,env=env).splitlines()
        symbols.append({s for s in names if 'ace6t_wifi_net_' in s})
        print('PASS arm64e',name,obj.stat().st_size,'bytes warnings',result.stderr.count(b'warning:'))
    assert symbols[1] and symbols[1] <= symbols[0], symbols[1] - symbols[0]
    print('PASS WLAN internal symbols from Probe resolved by Net',len(symbols[1]))


if __name__ == '__main__':
    if not __debug__:
        sys.exit('requires Python assertions')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--abi',action='store_true',help='read the local D74AP IO80211 call sites')
    parser.add_argument('--local',action='store_true',help='also compile both raw arm64e objects')
    parser.add_argument('--bound',action='store_true',help='require a matching local integrated archive recipe')
    parser.add_argument('--control', type=Path, help='also replay the pinned R60 plr-peripherals directory')
    options = parser.parse_args()
    if options.abi:
        abi()
    with tempfile.TemporaryDirectory(prefix='plr-wifi-') as name:
        tmp = Path(name)
        stage = tmp/'stage'
        env = dict(os.environ, TMPDIR=name, CLANG_MODULE_CACHE_PATH=str(tmp/'cache'),
                   PYTHONDONTWRITEBYTECODE='1', PLR_MPSS_CLIENT='0', PLR_PROJECT_ROOT=str(ROOT))
        sp.run([sys.executable,'-B',SCRIPTS/'plr_peripherals.py','--stage-only',stage],
               env=env,cwd=tmp,stdout=sp.DEVNULL,check=True)
        if options.local or options.bound:
            target(stage, tmp, env, options.bound)
        if options.control:
            old = options.control.resolve()
            for f, digest in {
                'Ace6tWifiNet.h':'c9c0772b6813c51cb29e472e13a4970fadb66f946cdd77b9b7e4bc7cd0ca375c',
                'Ace6tWifiNet.cpp':'ae24773fef23018a9f1cb1b5c9ad07f3423aba6dabb415dbe11458443f638eb5',
                'Ace6tWifiProbe.cpp':'06f5b213eb7867a19832ee816db47bfc5727d64f0f848beb9b082fe416779a3d',
                'WifiScan.h':'3634d5103b5dc42f5dfac3df9ede827fa50df03c25d61bf7603f3ac62f19baad',
                'WifiScanResult.h':'7d091fe603d738ad81bbe3918cb73a9cd3c47d5f4e29570b734c71335163342f',
            }.items():
                assert hashlib.sha256((old/f).read_bytes()).hexdigest() == digest
            (tmp/'control').mkdir()
            print('R60 control', flush=True)
            exercise(old,tmp/'control',env,control=True)
        print('R61 candidate', flush=True)
        exercise(stage,tmp,env)
        print('PASS offline fixtures only, WLAN device status unverified')
