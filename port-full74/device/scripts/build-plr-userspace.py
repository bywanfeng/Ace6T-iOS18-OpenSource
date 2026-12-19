#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build PLR110 arm64e iOS 18.6.2 (22G100) userspace helpers, launchd cache, and Audio HAL.

Outputs:
  work/full74/addon-stage/input-bin/ace6t-touch-state
  work/full74/addon-stage/input-bin/ace6t-wifi-dhcp
  work/full74/addon-stage/daemons/org.unixnu.{touch-state,wifi-dhcp}.plist
  work/full74/addon-stage/xpc/launchd.plist{,.sig}
  work/full74/addon-stage/userspace-trust.json
  work/full74/addon-stage/input-bin/fuxi-logdump
  work/full74/addon-stage/etc/logdump/processes.txt
  work/full74/addon-stage/audio/Ace6tAudio.driver and audio-trust.json
  work/full74/addon-stage/audio-tunings/AID0 and wallpaper
"""
import hashlib
import json
from pathlib import Path
import plistlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
ACE = ROOT / 'work/board/pinned/UniXNU-ace6t-ios27/board'
PKG = ROOT / 'port-full74/device/package'
STAGE = ROOT / 'work/full74/addon-stage'
AUDIO_STAGE = STAGE / 'audio'
NUWA = ROOT / 'work/ios18/nuwa/package'
LOG_PROCESSES = (
    'wifid', 'configd', 'backboardd', 'SpringBoard', 'iconservicesagent', 'PosterBoard',
    'audiomxd', 'mediaserverd', 'cameracaptured', 'locationd', 'bluetoothd', 'Preferences',
    'CommCenter', 'VirtualAudio', 'Camera', 'ace6t-wifi-dhcp', 'coreaudiod', 'lsd',
    'MobilePhone', 'callservicesd', 'WirelessRadioManagerd', 'powerd', 'powerlogHelperd',
    'PerfPowerServicesExtended', 'PerfPowerServices', 'powerdatad', 'PowerUIAgent', 'batteryintelligenced', 'voicememod', 'VoiceMemos',
    'Compass', 'Measure', 'arkitd', 'arkitcore', 'posterboardd', 'corebrightnessd',
    'assetsd', 'ReportCrash', 'runningboardd', 'audioclocksyncd', 'mediaplaybackd',
)
WALLPAPER = ('/Library/Wallpaper/Collections/iPhone-D73-D74.wallpaperCollection/Wallpapers/'
             '7600.Space_Black-D74.wallpaper/7600.DK_Background-430w-932h@3x~iphone.ca')
OS_DMG = ROOT / 'packages/d74ap/ipsw/22G100/OS.raw.dmg'
TRIPLE = 'arm64e-apple-ios18.0'

sys.path.insert(0, str(Path(__file__).resolve().parent))
import plr_apfs_ro  # noqa: E402


def read(cmd) -> str:
    return subprocess.check_output([str(c) for c in cmd], text=True).strip()


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check_arm64e(path: Path) -> None:
    magic, cputype, subtype = struct.unpack_from('<III', path.read_bytes(), 0)
    assert (magic, cputype, subtype & 0xffffff) == (0xfeedfacf, 0x100000c, 2), (
        f'{path}: expected arm64e Mach-O, got {(hex(magic), hex(cputype), subtype & 0xffffff)}'
    )


def sign_4k(path: Path, identifier: str, entitlements: Path | None = None) -> str:
    cmd = ['codesign', '--force', '--sign', '-', '--pagesize', '4096', '--identifier', identifier]
    if entitlements is not None:
        cmd += ['--entitlements', str(entitlements)]
    cmd.append(str(path))
    subprocess.run(cmd, check=True)
    subprocess.run(['codesign', '--verify', '--strict', str(path)], check=True)
    detail = subprocess.run(
        ['codesign', '--display', '--verbose=4', str(path)],
        capture_output=True, text=True, check=True,
    ).stderr
    m = re.search(r'^CDHash=([0-9a-f]{40})$', detail, re.M)
    assert m, f'{path}: missing CDHash:\n{detail}'
    assert re.search(r'^Page size=4096$', detail, re.M), f'{path}: page size != 4096'
    if entitlements is not None:
        expected = plistlib.loads(entitlements.read_bytes())
        actual = plistlib.loads(subprocess.check_output(
            ['codesign', '-d', '--entitlements', ':-', str(path)], stderr=subprocess.DEVNULL
        ))
        assert actual == expected, f'{path}: entitlements mismatch'
    return m.group(1)


def read_stock_launchd_plist() -> bytes:
    assert OS_DMG.is_file(), f'missing OS.raw.dmg: {OS_DMG}'
    vol = plr_apfs_ro.APFSVolume(str(OS_DMG))
    try:
        node = vol.lookup('/System/Library/xpc/launchd.plist')
        assert node is not None, 'missing /System/Library/xpc/launchd.plist in OS.raw.dmg'
        return vol.read_file(node[0])
    finally:
        vol.close()


def stage_wallpaper():
    # Leave the masks in the lower volume. Only the CAML and its new image
    # live in the top directory of the union mount.
    dest = STAGE / 'wallpaper'
    dest.mkdir(exist_ok=True)
    vol = plr_apfs_ro.APFSVolume(str(OS_DMG))
    try:
        def asset(name):
            node = vol.lookup(WALLPAPER + '/' + name)
            assert node and node[1] == 8, name
            return vol.read_file(node[0])
        caml = asset('main.caml')
        source = asset('assets/Background.HEIC')
    finally:
        vol.close()
    old = b'src="assets/Background.HEIC"'
    assert caml.count(old) == 1
    with tempfile.TemporaryDirectory() as tmp:
        heic = Path(tmp) / 'Background.HEIC'
        heic.write_bytes(source)
        png = dest / 'Background.png'
        subprocess.run(['sips', '-s', 'format', 'png', str(heic), '--out', str(png)], check=True)
        raw = png.read_bytes()
        assert raw[:8] == b'\x89PNG\r\n\x1a\n' and all(struct.unpack_from('>II', raw, 16))
        print(f'D74 wallpaper PNG: {len(raw)} B')
    (dest / 'main.caml').write_bytes(caml.replace(old, b'src="Background.png"'))


def main() -> int:
    ios_sdk = read(['xcrun', '--sdk', 'iphoneos', '--show-sdk-path'])
    mac_sdk = read(['xcrun', '--sdk', 'macosx', '--show-sdk-path'])
    print(f'iPhoneOS SDK: {ios_sdk}\nmacOS SDK:    {mac_sdk}')

    input_bin = STAGE / 'input-bin'
    daemons = STAGE / 'daemons'
    xpc_dir = STAGE / 'xpc'
    for d in (input_bin, daemons, xpc_dir):
        d.mkdir(parents=True, exist_ok=True)

    # 1. PlrTouchState.c -> input-bin/ace6t-touch-state
    touch_bin = input_bin / 'ace6t-touch-state'
    subprocess.run([
        'xcrun', 'clang', '-target', TRIPLE, '-isysroot', ios_sdk,
        '-Os', '-Wall', '-Wextra', '-Werror', '-fstack-protector-strong',
        str(PKG / 'PlrTouchState.c'),
        '-lobjc', '-framework', 'CoreFoundation', '-framework', 'IOKit',
        '-o', str(touch_bin),
    ], check=True)
    touch_bin.chmod(0o755)
    touch_cdhash = sign_4k(touch_bin, 'org.unixnu.touch-state', ACE / 'package/Ace6tTouchState.entitlements.plist')
    check_arm64e(touch_bin)

    # 2. Ace6tWifiConfig.c -> input-bin/ace6t-wifi-dhcp
    wifi_bin = input_bin / 'ace6t-wifi-dhcp'
    with tempfile.TemporaryDirectory() as tmp:
        # Only adapt the temporary source. The pinned helper assumes en0
        # and stops after the first SCPreferences failure.
        body = (ACE / 'package/Ace6tWifiConfig.c').read_text().split('int main(void) {')
        assert len(body) == 2 and body[0].count('CFSTR("en0")') == 2
        impl = body[0].replace('char service_id[128]) {', 'char service_id[128], CFStringRef station_name) {')
        impl = impl.replace('CFSTR("en0")', 'station_name')
        impl = impl.replace('SCPreferencesLock(prefs,true)', 'SCPreferencesLock(prefs,false)')
        (Path(tmp) / 'Ace6tWifiService.inc').write_text(impl)
        wifi_ent = Path(tmp) / 'wifi-ent.plist'
        wifi_ent.write_bytes(plistlib.dumps({'com.apple.private.security.no-container': True}))
        subprocess.run([
            'xcrun', 'clang', '-target', TRIPLE, '-isysroot', ios_sdk,
            '-O2', '-fstack-protector-strong',
            '-I', tmp, '-Wall', '-Wextra', '-Werror', str(PKG / 'PlrWifiConfig.c'),
            '-framework', 'CoreFoundation',
            '-o', str(wifi_bin),
        ], check=True)
        wifi_bin.chmod(0o755)
        wifi_cdhash = sign_4k(wifi_bin, 'org.unixnu.wifi-dhcp', wifi_ent)
        check_arm64e(wifi_bin)

    log_bin = input_bin / 'fuxi-logdump'
    # Keep Nuwa's rate limiter but include this board's audio/camera messages.
    # Existing noise filters otherwise discard power history diagnostics.
    log_source = (NUWA / 'fuxi-logdump.m').read_text()
    needle = '"fuxi-camera-hal",'
    assert log_source.count(needle) == 1
    log_source = log_source.replace(needle, needle + """
        "plr-camera-hal", "Ace6t speaker", "Ace6tAudio", "PowerLog", "BatteryUsage",
        "IMU", "CMDeviceMotion", "ARSession", "ARWorldTracking", "AVCaptureSession",
        "SIMStatus", "UIM service", "Apple80211", "IO80211", "WiFiManager",
        "CoreBrightness", "IconServices", "iconservices", "Wallpaper", """)
    log_source = log_source.replace('"IOPowerSources",','').replace('"com.apple.iokit.powerdxpc",','')
    log_label = 'org.unixnu.fuxi.logdump'
    subprocess.run([
        'xcrun', 'clang', '-target', TRIPLE, '-isysroot', ios_sdk,
        '-O2', '-g0', '-fobjc-arc', '-fstack-protector-strong', '-framework', 'Foundation',
        '-x', 'objective-c', '-', '-o', str(log_bin),
    ], input=log_source, text=True, check=True)
    log_bin.chmod(0o755)
    with tempfile.TemporaryDirectory() as tmp:
        ent = Path(tmp) / 'logdump.plist'
        ent.write_bytes(plistlib.dumps(dict.fromkeys((
            'com.apple.private.security.no-container', 'platform-application',
            'com.apple.private.logging.diagnostic', 'com.apple.diagnosticd.diagnostic',
            'com.apple.private.logging.stream',
        ), True)))
        log_hash = sign_4k(log_bin, log_label, ent)
    check_arm64e(log_bin)
    log_config = STAGE / 'etc/logdump/processes.txt'
    log_config.parent.mkdir(parents=True, exist_ok=True)
    assert 0 < len(set(LOG_PROCESSES)) == len(LOG_PROCESSES) <= 64
    assert all(0 < len(p.encode('ascii')) < 48 and not any(c in p for c in '\r\n#') for p in LOG_PROCESSES)
    log_config.write_text('\n'.join(LOG_PROCESSES) + '\n')
    assert tuple(log_config.read_text().splitlines()) == LOG_PROCESSES
    log_plist = daemons / (log_label + '.plist')
    log_plist.write_bytes(plistlib.dumps(dict(
        Label=log_label, ProgramArguments=['/usr/bin/fuxi-logdump'],
        RunAtLoad=True, KeepAlive={'SuccessfulExit': False}, ThrottleInterval=15,
    )))

    # 3. Stage LaunchDaemon plists
    touch_plist = daemons / 'org.unixnu.touch-state.plist'
    wifi_plist = daemons / 'org.unixnu.wifi-dhcp.plist'
    shutil.copyfile(ACE / 'package/Ace6tTouchState.plist', touch_plist)
    shutil.copyfile(ACE / 'package/Ace6tWifiConfig.plist', wifi_plist)

    # 4. Merge into iOS 18.6.2 (22G100) /System/Library/xpc/launchd.plist and detach-sign
    stock_raw = read_stock_launchd_plist()
    original = plistlib.loads(stock_raw)
    merged = plistlib.loads(stock_raw)
    jobs = merged['LaunchDaemons']
    added = []
    for p in (touch_plist, wifi_plist, log_plist):
        job = plistlib.loads(p.read_bytes())
        assert job['Label'].startswith('org.unixnu.'), p
        key = '/System/Library/LaunchDaemons/' + p.name
        assert key not in jobs, f'duplicate launchd key: {key}'
        jobs[key] = job
        added.append(key)
    assert all(merged[k] == v for k, v in original.items() if k != 'LaunchDaemons')
    assert all(jobs[k] == v for k, v in original['LaunchDaemons'].items())

    icon = '/System/Library/LaunchDaemons/com.apple.iconservices.iconservicesagent.plist'
    jobs[icon].setdefault('EnvironmentVariables', {}).update(
        FORCE_SOFTWARE_RENDERER='0', CI_ENABLE_METAL_GPU='0',
        CI_ENABLE_METAL_DAG='0', CI_ENABLE_FUNCTION_STITCHING='0',
    )
    cache_plist = xpc_dir / 'launchd.plist'
    cache_sig = xpc_dir / 'launchd.plist.sig'
    cache_plist.write_bytes(plistlib.dumps(merged, fmt=plistlib.FMT_XML, sort_keys=False))
    subprocess.run(['plutil', '-convert', 'binary1', str(cache_plist)], check=True)
    assert plistlib.loads(cache_plist.read_bytes()) == merged, 'launchd.plist binary1 round-trip failed'

    cache_sig.unlink(missing_ok=True)
    subprocess.run([
        'codesign', '--force', '--sign', '-', '--pagesize', '4096',
        '--digest-algorithm', 'sha256',
        '--identifier', 'org.unixnu.plr.launchd-cache',
        '--detached', str(cache_sig), str(cache_plist),
    ], check=True)
    subprocess.run(['codesign', '--verify', '--detached', str(cache_sig), str(cache_plist)], check=True)
    sig_detail = subprocess.run(
        ['codesign', '--display', '--verbose=4', '--detached', str(cache_sig), str(cache_plist)],
        capture_output=True, text=True, check=True,
    ).stderr
    m_sig = re.search(r'^CDHash=([0-9a-f]{40})$', sig_detail, re.M)
    assert m_sig, f'launchd.plist.sig missing CDHash:\n{sig_detail}'
    cache_cdhash = m_sig.group(1)

    userspace_trust = {
        'target': 'ios18',
        'triple': TRIPLE,
        'cdhashes': {
            'ace6t-touch-state': touch_cdhash,
            'ace6t-wifi-dhcp': wifi_cdhash,
            'launchd.plist.sig': cache_cdhash,
            'fuxi-logdump': log_hash,
        },
        'launchd_cache': {
            'source_sha256': hashlib.sha256(stock_raw).hexdigest(),
            'output_sha256': sha256(cache_plist),
            'sig_sha256': sha256(cache_sig),
            'original_jobs': len(original['LaunchDaemons']),
            'added_jobs': added,
            'modified_jobs': [icon],
        },
    }
    (STAGE / 'userspace-trust.json').write_text(json.dumps(userspace_trust, indent=2) + '\n')

    # 5. Compile & 4K-sign Ace6tAudio.driver and prepare the matching AID0 profiles
    AUDIO_STAGE.mkdir(parents=True, exist_ok=True)
    audio_bundle = AUDIO_STAGE / 'Ace6tAudio.driver'
    shutil.rmtree(audio_bundle, ignore_errors=True)
    audio_bundle.mkdir(parents=True)
    with tempfile.TemporaryDirectory() as tmp:
        ca_hdr = Path(tmp) / 'CoreAudio'
        ca_hdr.mkdir()
        src_hdr = Path(mac_sdk) / 'System/Library/Frameworks/CoreAudio.framework/Headers'
        for name in ('AudioServerPlugIn.h', 'AudioHardwareBase.h', 'AudioHardware.h'):
            (ca_hdr / name).symlink_to(src_hdr / name)
        audio_exe = audio_bundle / 'Ace6tAudio'
        subprocess.run([
            'xcrun', 'clang', '-target', TRIPLE, '-isysroot', ios_sdk,
            '-I', tmp, '-I', str(ACE / 'package'),
            '-O2', '-g0', '-Wall', '-Wextra', '-Werror', '-bundle', '-fvisibility=hidden',
            '-framework', 'AudioToolbox', '-framework', 'CoreFoundation', '-framework', 'IOKit',
            str(ACE / 'hal/Ace6tAudioPlugIn.c'),
            str(ACE / 'hal/Ace6tSpeakerProtectionUnit.c'),
            '-o', str(audio_exe),
        ], check=True)
        info = plistlib.loads((ACE / 'hal/Info.plist').read_bytes())
        info['MinimumOSVersion'] = '18.0'
        (audio_bundle / 'Info.plist').write_bytes(plistlib.dumps(info, fmt=plistlib.FMT_XML))
        audio_cdhash = sign_4k(audio_bundle, 'org.unixnu.ace6t.audio')
        check_arm64e(audio_exe)
    (STAGE / 'audio-trust.json').write_text(json.dumps({
        'target': 'ios18',
        'triple': TRIPLE,
        'minimum_os_version': '18.0',
        'staged_in_addon': True,
        'cdhashes': {'Ace6tAudio': audio_cdhash},
        'executable_bytes': (audio_bundle / 'Ace6tAudio').stat().st_size,
    }, indent=2) + '\n')

    subprocess.run([sys.executable, '-B', ACE / 'scripts/build-ace6t-vad-tunings.py',
                    STAGE / 'audio-tunings'], check=True)
    stage_wallpaper()
    print(f'  fuxi-logdump: {log_bin.stat().st_size} B, CDHash={log_hash}')
    print(
        'PASS userspace build:\n'
        f'  ace6t-touch-state:  {touch_bin.stat().st_size} B, CDHash={touch_cdhash}\n'
        f'  ace6t-wifi-dhcp:    {wifi_bin.stat().st_size} B, CDHash={wifi_cdhash}\n'
        f'  launchd.plist:      {cache_plist.stat().st_size} B ({len(original["LaunchDaemons"])} + {len(added)} jobs), sig CDHash={cache_cdhash}\n'
        f'  Ace6tAudio.driver:  {(audio_bundle / "Ace6tAudio").stat().st_size} B, CDHash={audio_cdhash}'
    )
    return 0


if __name__ == '__main__':
    sys.exit(main())
