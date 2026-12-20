#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile staged WLAN control functions against synthetic OS and CE queues. No network."""
import argparse
from hashlib import sha256
import os
from pathlib import Path
import runpy
import struct
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
SCRIPTS = ROOT / 'port-full74/device/scripts'


def section(text, begin, end):
    pos = text.index(begin)
    return text[pos:text.index(end, pos)]


def power_abi():
    """Check the read-only IO80211 type-19 constructors, not a running daemon."""
    v = runpy.run_path(str(SCRIPTS/'plr_apfs_ro.py'))['APFSVolume'](
        ROOT/'packages/d74ap/ipsw/22G100/SystemOS.raw.dmg')
    try:
        inode = v.lookup('/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e.38')[0]
        header = v.read_file_range(inode, 0, 4096)
        assert header[88:104].hex() == '0669710c3b26308d863b4e833c491847'
        at, count = struct.unpack_from('<II', header, 0x138)
        maps = [struct.unpack_from('<QQQ', header, at+56*i) for i in range(count)]

        def word(addr):
            base, size, offset = next(r for r in maps if r[0] <= addr and addr+4 <= r[0]+r[1])
            return struct.unpack('<I', v.read_file_range(inode,offset+addr-base,4))[0]

        def branch(addr, target, link=True):
            op = 0x94000000 if link else 0x14000000
            assert word(addr) == op | (((target-addr)//4) & 0x3ffffff)

        # SET reads back the array length before issuing a same-count request.
        assert word(0x210399800) == word(0x210399894) == 0x52800001 | (19 << 5)
        branch(0x210399808,0x210387ae8)
        branch(0x2103998a4,0x21037ac38)
        # Dispatch tables indexed by 19-1 (SET) and 19+1 (GET, two levels).
        assert word(0x21037ad04) == 0x51000670
        assert 0x21037ad24 + word(0x21039f2a8+18*4) == 0x21037c320
        assert word(0x210387be0) == 0x11000510
        assert 0x210387c04 + word(0x2103995f0+20*4) == 0x210387d9c
        branch(0x210387dd0,0x21037ffc4)
        assert word(0x21038006c) == 0x11000670
        assert 0x210380090 + word(0x21039f008+20*4) == 0x210381478
        assert word(0x21037c320) == word(0x210381478) == 0x52800028  # version 1
        assert word(0x21037c390) == word(0x210381490) == 0x52800308  # length 24
        assert word(0x21037c324) == 0xb90073e8   # SET version at sp + 0x70
        assert word(0x21037c38c) == 0xb90077f6   # count at +4
        assert word(0x21037c358) == 0x91002118   # values at +8
        assert word(0x21037c380) == 0x91001318   # 4-byte stride
        branch(0x21037c394,0x21037e688,False)
        assert word(0x21037e688) == 0xb81883a8   # SET req.length
        assert word(0x21038147c) == 0xb90083e8   # GET version at sp + 0x80
        assert word(0x210381494) == 0xb9001b08   # GET req.length
        assert word(0x2103814ac) == 0xb94087e8   # count at +4
        assert word(0x2103814b8) == 0x910022d7   # values at +8
        branch(0x2103814a4,0x21038a874)
        print('PASS 22G100 IO80211 GET/SET 19, 24 B, version/count/radios at 0/4/8', flush=True)
    finally:
        v.close()


def exercise(stage, tmp, env, old=False):
    net = (stage/'Ace6tWifiNet.cpp').read_text()
    probe = (stage/'Ace6tWifiProbe.cpp').read_text()
    def n(a, b): return section(net, a, b)
    def p(a, b): return section(probe, a, b)
    # No live sockets. Use the actual SET/GET, requests, completions, worker
    # cursor and PHY decisions. Omit IOKit infrastructure and radio transmission.
    src = [
        n('struct Request {', 'IOLock *lock;'),
        n('char ifname[IFNAMSIZ], country', 'struct AssociationLinkEvent'),
        n('struct AssociationLinkEvent', 'void postEvent('),
        n('mbuf_t clearLinkLocked()', 'errno_t deviceIoctl('),
        'void boot() { IOLockLock(lock);',
        n('    plrSurvey = PlrSurvey::Live;', '    ifnet_set_flags(interface, IFF_UP'),
        '}',
        n('void ace6t_wifi_net_stop() {', '    if (networkStack &&'),
        '}',
        n('int ace6t_wifi_net_link_up(', 'void ace6t_wifi_net_join_history('),
        n('void ace6t_wifi_net_link_down() {', 'void ace6t_wifi_net_reo_flush('),
        n('bool ace6t_wifi_net_scan_request(', '/* BUILD123_WIFI_LOCKFREE_SNAPSHOT */'),
        '''unsigned bootSurveys;
        int initial() {
            constexpr unsigned surveyStage = 6;
            Ace6tWifiScanRequest filter{};
            Ace6tWifiBss scanResults[1]{};
            int status;
            auto scanOnce = [&](const Ace6tWifiScanRequest &r, unsigned &count, bool) {
                assert(r.channels == kPlrAllChannels);
                ++bootSurveys;
                count = 1;
                scanResults[0].frequency = 2472;
                scanResults[0].ssidBytes = 1;
                scanResults[0].ssid[0] = 'x';
                return 0;
            };''',
        section(probe[probe.index('    const auto serviceScan ='):].split('    Ace6tWifiScanRequest filter{};',1)[1],
                '    unsigned total = 0;', '    if (!status && testSsid[0]) {'),
        '    return status; }',
        # Exercise the real rate retry predicates. Only inject failures,
        # never pass a request to the radio or authentication functions.
        '''unsigned rateAttempts(int error, uint32_t activeGeneration) {
            unsigned attempts = 0;
            int status, htc=0, endpoint=0, mac=0, joinBss=0, joinChannels[1]{};
            int poll=0, serviceScan=0, values[1]{}, i=0;
            auto probeAssociation = [&](int,int,int,int,int,int,int,int *, unsigned tier) {
                attempts |= 1u << tier;
                return error;
            };''',
        p('                        status = probeAssociation(htc, endpoint, mac, joinBss, joinChannels[i], poll, serviceScan, values, 2u);',
          '                        __atomic_store_n(&userJoinPhase,'),
        '    return attempts; }',
        p('uint16_t le16(', 'void observeWlanDebug('),
        p('void putLittle(', 'struct WlfwTlvWriter'),
        p('template <typename Poll>\nbool wait(', 'static_assert(kCe1.buffers'),
        p('struct JoinChannel {', 'void readJoinChannels('),
        p('struct Ace6tPhyPlan {' if old else 'constexpr uint32_t plrHtMode(', 'bool getJoinRates('),
        '''uint32_t peer(const Ace6tWifiBss &bss, const Ace6tPhyPlan &phyPlan, bool useHt, bool useVht) {
             const unsigned legacyMode = bss.frequency >= 5000 ? 0 : 1;
             const bool useHe = false;''',
        p('        uint32_t finalMode = legacyMode;', '        const uint32_t effNss ='),
        '    return finalMode; }',
        'struct Htc {',
        p('    struct RxCursor {','    unsigned controlIndex ='),
        p('    struct Frame {','    HtcProbe('),
        p('    void receiveCredits(', '    int openRxDestination('),
        p('    template <typename Poll>\n    int receive(Frame &out', '// PLR110\'s WMI_RESOURCE_CONFIG'),
    ]
    (tmp/'stage.inc').write_text('\n'.join(src))
    exe = tmp/('old' if old else 'new')
    subprocess.run(['xcrun','clang++','-std=c++17','-O1','-Wall','-Wextra','-Werror',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all',
                    *(['-DPLR_CONTROL'] if old else []),
                    '-I',tmp,'-I',stage,HERE/'test-wifi.cpp','-o',exe],
                   cwd=tmp,env=env,check=True)
    subprocess.run([exe],cwd=tmp,env=env,check=True,timeout=20)


if __name__ == '__main__':
    if not __debug__:
        sys.exit('assertions required')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--control', type=Path, help='pinned R61 plr-peripherals directory')
    parser.add_argument('--abi', action='store_true', help='check the donor IO80211 power request layout')
    opt = parser.parse_args()
    if opt.abi:
        power_abi()
    with tempfile.TemporaryDirectory(prefix='plr-wifi-') as name:
        tmp = Path(name)
        (tmp/'libkern').mkdir()
        (tmp/'libkern/libkern.h').write_text('#include <string.h>\n')
        stage = tmp/'stage'
        env = dict(os.environ, TMPDIR=name, CLANG_MODULE_CACHE_PATH=str(tmp/'cache'),
                   PYTHONDONTWRITEBYTECODE='1', PLR_MPSS_CLIENT='0', PLR_PROJECT_ROOT=str(ROOT))
        subprocess.run([sys.executable,'-B',SCRIPTS/'plr_peripherals.py','--stage-only',stage],
                       env=env,cwd=tmp,stdout=subprocess.DEVNULL,check=True)
        if opt.control:
            old = opt.control.resolve()
            for filename, digest in (
                ('Ace6tWifiNet.cpp','c1fb2dd32d96be1cd8a11d60cb78a68fed7201736e148b6f1b9a91c7bae63205'),
                ('Ace6tWifiNet.h','962d092455ca5e5415d77a420d3bcf9556bcde1414d7d6aecfdc7f985888674d'),
                ('Ace6tWifiProbe.cpp','1ad85d1f9161c832bc445b15f062de0131d6f588085549ffe870653a551f5af0')):
                assert sha256((old/filename).read_bytes()).hexdigest() == digest
            for header in ('WifiScan.h','WifiScanResult.h'):
                assert (old/header).read_bytes() == (stage/header).read_bytes()
            exercise(old,tmp,env,old=True)
        exercise(stage,tmp,env)
