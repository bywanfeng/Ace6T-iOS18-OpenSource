#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check the exact InterfaceNamer observer offline. No configd or device calls."""
from pathlib import Path
import argparse
import runpy
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
SOURCE = ROOT/'port-full74/device/package/PlrWifiConfig.c'


def target(folder):
    # Match the production userspace build without signing or staging a binary.
    pinned = ROOT/'work/board/pinned/UniXNU-ace6t-ios27/board/package/Ace6tWifiConfig.c'
    parts = pinned.read_text().split('int main(void) {')
    assert len(parts) == 2 and parts[0].count('CFSTR("en0")') == 2
    inc = parts[0].replace('char service_id[128]) {', 'char service_id[128], CFStringRef station_name) {')
    inc = inc.replace('CFSTR("en0")', 'station_name').replace('SCPreferencesLock(prefs,true)', 'SCPreferencesLock(prefs,false)')
    (folder/'Ace6tWifiService.inc').write_text(inc)
    sdk = subprocess.check_output(['xcrun', '--sdk', 'iphoneos', '--show-sdk-path'], text=True).strip()
    binary = folder/'wifi'
    subprocess.run(['xcrun', 'clang', '-target', 'arm64e-apple-ios18.0', '-isysroot', sdk, '-O2',
                    '-fstack-protector-strong', '-I', folder, '-Wall', '-Wextra', '-Werror', SOURCE,
                    '-framework', 'CoreFoundation', '-o', binary], check=True)
    exports = subprocess.check_output(['nm', '-u', binary], text=True)
    assert '_dispatch_after_f' in exports and '_dispatch_async_f' in exports
    assert '_SCDynamicStore' not in exports and '_mkdir' not in exports
    body = binary.read_bytes()
    for marker in (b'PLR ifname v1', b'Plugin:InterfaceNamer', b'State:/Plugin/InterfaceNamer',
                   b'*QUIET*', b'*COMPLETE*', b'*TIMEOUT*', b'SCDynamicStoreCopyValue'):
        assert marker in body, marker
    print('PASS R60 arm64e Wi-Fi observer linked in complete helper')


def validate():
    guard = runpy.run_path(str(ROOT/'work/full74/plrlogprivacy.py'))
    classify, filt = guard['ui_metric'], guard['Filter']
    line = b'PLR ifname v1 ms=1234 n=3 state=5 marks=107 alias=2 alt=0 quiet=125 complete=875 timeout=4294967295'
    assert classify(line)[0] == 'PLR ifname v1'
    for bad in [line.replace(b'alias=2', b'alias=7'), line.replace(b'n=3', b'n=16'),
                line.replace(b'state=5', b'state=7'), line.replace(b'marks=107', b'marks=256'),
                line+b' text', line+b'0']:
        assert not classify(bad)
    wire = line+b'\n'
    for i in range(len(wire) + 1):
        f = filt(local_ui=True)
        assert f.push(wire[:i]) + f.push(wire[i:]) == wire
    print('PASS R60 InterfaceNamer metric bounds and split records')


def main():
    if not __debug__:
        raise SystemExit('Tests require Python assertions')
    parser = argparse.ArgumentParser()
    parser.add_argument('--target', action='store_true')
    args = parser.parse_args()
    source = SOURCE.read_text()
    logic = source[source.index('enum PlrNamerState'):source.index('// One outstanding read')]
    observer = source[source.index('enum PlrNamerState'):source.index('int main(void)')]
    assert all(x not in observer for x in ('SCDynamicStoreSet', 'mkdir(', 'SCPreferences', 'chmod(', 'sleep('))
    assert 'dispatch_after_f(' in observer and 'dispatch_async_f(' in source
    with tempfile.TemporaryDirectory(prefix='plr-namer-') as temp:
        folder = Path(temp)
        (folder/'logic.inc').write_text(logic)
        subprocess.run(['xcrun', 'clang', '-std=c11', '-O1', '-g0', '-Wall', '-Wextra', '-Werror',
                        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I', folder,
                        HERE/'test-namer.c', '-framework', 'CoreFoundation', '-o', folder/'test'], check=True)
        subprocess.run([folder/'test'], check=True)
        if args.target:
            target(folder)
    validate()


if __name__ == '__main__':
    main()
