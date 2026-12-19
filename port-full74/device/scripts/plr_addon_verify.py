# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check the bytes read by the boot loader, including detached launchd signatures."""
import hashlib
import json
from pathlib import Path
import plistlib
import re
import struct
import subprocess
import tempfile
import zlib

EXEC = {
    'camera/H13ISP.mediacapture', 'audio/Ace6tAudio.driver/Ace6tAudio',
    'addons/NativeAdrenoMetal.bundle/NativeAdrenoMetal',
    'addons/NativeAdrenoMetal.bundle/libvulkan_freedreno.dylib',
    'input-bin/ace6t-touch-state', 'input-bin/ace6t-wifi-dhcp', 'input-bin/fuxi-logdump',
}


def entries(blob):
    if not __debug__:
        raise RuntimeError('assertions required')
    magic, count, zero, size = struct.unpack_from('<8sIIQ', blob)
    assert magic == b'NGPUADD2' and 0 < count <= 4096 and not zero and size == len(blob) <= 43_007_120
    at = 24
    contents = {}
    remaining = 128 * 1024**2
    for _ in range(count):
        n, mode, raw, packed = struct.unpack_from('<IIQQ', blob, at)
        at += 24
        assert 1 < n <= 160 and 0 < raw <= remaining and packed and blob[at+n-1] == 0
        name = blob[at:at+n-1].decode('ascii')
        assert name not in contents and '\0' not in name and '..' not in name
        assert all(part not in ('', '.') for part in name.split('/'))
        assert mode == (0o755 if name in EXEC else 0o644), name
        at += (n + 7) & ~7
        assert at + packed <= size
        stream = zlib.decompressobj()
        data = stream.decompress(blob[at:at+packed], raw + 1)
        assert stream.eof and not stream.unused_data and len(data) == raw, name
        contents[name] = data
        remaining -= raw
        at += (packed + 7) & ~7
    assert at == size
    return contents


def verify(blob, stage, trusted):
    files = entries(blob)
    manifests = {p.name: json.loads(p.read_bytes()) for p in stage.glob('*-trust.json')}
    assert set(manifests) == {f'{m}-trust.json' for m in ('audio', 'camera', 'turnip', 'userspace')}
    digests = {}
    for manifest in manifests.values():
        for name, h in manifest['cdhashes'].items():
            assert name not in digests and re.fullmatch('[a-f0-9]{40}', h)
            digests[name] = h
        for path, h in manifest.get('files', {}).items():
            assert hashlib.sha256(files[path]).hexdigest() == h, path
    assert set(digests) == {Path(p).name for p in EXEC} | {'launchd.plist.sig'}
    assert sorted(digests.values()) == sorted(trusted)
    for name, data in files.items():
        if not name.startswith('fw/'):
            assert data == (stage / name).read_bytes(), name
    # Preserve each complete signed bundle and the launchd cache
    # with its detached signature. Never run the packaged programs on the Mac.
    with tempfile.TemporaryDirectory() as scratch:
        base = Path(scratch)
        for key, data in files.items():
            if key.startswith('fw/'):
                continue
            dst = base / key
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(data)
            dst.chmod(0o755 if key in EXEC else 0o644)
        for key in sorted(EXEC | {'xpc/launchd.plist.sig'}):
            name = Path(key).name
            f = base / key
            if key in EXEC:
                magic, cpu, sub = struct.unpack_from('<III', files[key])
                assert (magic, cpu, sub & 0xffffff) == (0xfeedfacf, 0x100000c, 2)
                args = [f]
            else:
                cache = base / 'xpc/launchd.plist'
                args = ['--detached', f, cache]
            subprocess.run(['codesign', '--verify', '--strict', *args], check=True)
            rec = subprocess.run(['codesign', '--display', '--verbose=4', *args],
                                 capture_output=True, text=True, check=True).stderr.splitlines()
            assert 'CDHash=' + digests[name] in rec and 'Page size=4096' in rec, name
    jobs = plistlib.loads(files['xpc/launchd.plist'])['LaunchDaemons']
    for service in ('fuxi.logdump', 'touch-state', 'wifi-dhcp'):
        label = 'org.unixnu.' + service
        job = plistlib.loads(files[f'daemons/{label}.plist'])
        assert jobs[f'/System/Library/LaunchDaemons/{label}.plist'] == job
        assert job['Label'] == label and job['RunAtLoad']
        assert 'input-bin/' + Path(job['ProgramArguments'][0]).name in EXEC
    icon = jobs['/System/Library/LaunchDaemons/com.apple.iconservices.iconservicesagent.plist']
    assert all(icon['EnvironmentVariables'][var] == '0' for var in (
        'FORCE_SOFTWARE_RENDERER', 'CI_ENABLE_METAL_GPU', 'CI_ENABLE_METAL_DAG', 'CI_ENABLE_FUNCTION_STITCHING'))
    cfg = files['etc/logdump/processes.txt'].decode('ascii').splitlines()
    assert len(set(cfg)) == len(cfg) <= 64 and all(0 < len(p) < 48 for p in cfg)
    assert {'backboardd', 'SpringBoard', 'wifid', 'configd', 'Preferences', 'CommCenter', 'Camera',
            'iconservicesagent', 'audiomxd', 'MobilePhone', 'VoiceMemos', 'Compass', 'Measure',
            'PerfPowerServices', 'PerfPowerServicesExtended'} <= set(cfg)
    assert b'Background.png' in files['wallpaper/main.caml']
    assert files['wallpaper/Background.png'].startswith(b'\x89PNG')
    assert len([p for p in files if p.startswith('camera-d74/')]) == 13
    assert plistlib.loads(files['camera-d74/AVCaptureSession.plist'])
    assert 'audio-tunings/AID0/VAD/graph_configurations.plist' in files
    assert len([p for p in files if p.startswith('fw/adsp/')]) == 56
    assert len([p for p in files if p.startswith('fw/wifi/wcn7750/')]) == 16
    assert len([p for p in files if p.startswith('fw/bt/')]) == 3
    return dict(files=len(files), bytes=len(blob), raw=sum(map(len, files.values())),
                cdhashes=len(digests), processes=len(cfg), jobs=len(jobs))
