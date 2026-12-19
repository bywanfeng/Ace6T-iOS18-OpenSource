#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build only the 22G100 D74 camera overlay and its signed arm64e capture plugin."""
import argparse
import json
from pathlib import Path
import plistlib
import runpy
import shutil
import subprocess as sp
import sys
import tempfile

sys.dont_write_bytecode = True
from plr_apfs_ro import APFSVolume
from plr_camera_patch import patch_hal

if not __debug__:
    raise RuntimeError('Camera build requires Python assertions')
SCRIPT = Path(__file__).resolve()
ROOT = SCRIPT.parents[3]
PKG = SCRIPT.parents[1] / 'package'
NUWA = ROOT / 'work/ios18/nuwa'
STAGE = ROOT / 'work/full74/addon-stage'
PLISTS = '/System/Library/PrivateFrameworks/CMCapture.framework/D74'
HAL = 'H13ISP.mediacapture'
USERS = runpy.run_path(str(SCRIPT.with_name('build-plr-userspace.py')))
sha256 = USERS['sha256']
PINS = {
    'camera/NuwaIspCapture.m': 'd9d7e873246ba5b50ff5487abc7ce1badde81a1361a9f6469d5e3fcf36b821ee',
    'camera/NuwaCameraFill.h': '0231dfadb0522c4ee0a39a4427d98d2af111a8c528fef8c91c84b22030dd05c9',
    'camera/vcp_hevc.cfg': '81acbc9a22c1e635e46e81590e48be0cdd4a8981d065a84553c78261364e5c9f',
    'scripts/sanitize-camera-d64.py': '1f6ff8b2390fb81fb3724128ccccf20018df866c7400f0957120ae780755cebf',
}


def camera_config(raw: Path, clean: Path):
    raw.mkdir()
    volume = APFSVolume(str(USERS['OS_DMG']))
    try:
        for name, ino, kind in volume.list_dir(volume.lookup(PLISTS)[0]):
            assert kind == 8 and name == Path(name).name and name.endswith('.plist'), name
            (raw / name).write_bytes(volume.read_file(ino))
    finally:
        volume.close()
    assert len(list(raw.iterdir())) == 13
    sanitizer = runpy.run_path(str(NUWA / 'scripts/sanitize-camera-d64.py'))
    report = sanitizer['sanitize_dir'](raw, clean, path_b1=True)
    assert report['plist_count'] == 13
    session = clean / 'AVCaptureSession.plist'
    setup = clean / 'CameraSetup.plist'
    session_data = plistlib.loads(session.read_bytes())
    setup_data = plistlib.loads(setup.read_bytes())
    wanted = ('Back Camera', 'Front Camera', 'Microphone')
    kept = [d for d in session_data['AVCaptureDevices'] if d['uniqueName'] in wanted]
    assert tuple(d['uniqueName'] for d in kept) == wanted
    session_data['AVCaptureDevices'] = kept
    for dev in kept[:2]:
        dev['hasFlash'] = False
    assert kept[0]['hasTorch']
    tuning = setup_data['TuningParameters']
    ids = {k: tuning['DefaultSensorIDs'][k] for k in ('PortTypeBack', 'PortTypeFront')}
    assert ids == {'PortTypeBack': '0x0803', 'PortTypeFront': '0x0714'}
    tuning['DefaultSensorIDs'] = ids
    for dst, obj in ((setup, setup_data), (session, session_data)):
        dst.write_bytes(plistlib.dumps(obj, fmt=plistlib.FMT_BINARY, sort_keys=False))
        sanitizer['audit_sanitized'](plistlib.loads(dst.read_bytes()), dst.name)
    return {d['uniqueName']: d for d in kept}


def build(output: Path):
    for name, digest in PINS.items():
        assert sha256(NUWA / name) == digest, 'Nuwa source revision changed: ' + name
    output.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(dir=output, prefix='.plr-camera-') as temp:
        tmp = Path(temp)
        media = tmp / 'camera'
        media.mkdir()
        d74 = tmp / 'camera-d74'
        devices = camera_config(tmp / 'original', d74)
        src = tmp / 'PlrIspCapture.m'
        src.write_text(patch_hal(NUWA / 'camera', devices))
        binary = media / HAL
        sdk = sp.check_output(['xcrun', '--sdk', 'iphoneos', '--show-sdk-path'], text=True).strip()
        sp.run(['xcrun', 'clang', '-target', USERS['TRIPLE'], '-isysroot', sdk, '-I', PKG,
                '-O2', '-g0', '-fobjc-arc', '-fvisibility=hidden', '-fstack-protector-strong',
                '-Wall', '-Wextra', '-Werror', '-dynamiclib', '-install_name',
                '/System/Library/MediaCapture/' + HAL, '-framework', 'Foundation',
                '-framework', 'CoreFoundation', '-framework', 'CoreMedia', '-framework', 'CoreVideo',
                '-framework', 'IOSurface', '-framework', 'IOKit', src, '-o', binary], check=True)
        binary.chmod(0o755)
        USERS['check_arm64e'](binary)
        exports = sp.check_output(['nm', '-gUj', binary], text=True).splitlines()
        assert {'_H13ISPCaptureDeviceCreate', '_ISPCaptureDeviceCreate'} <= set(exports)
        imports = sp.check_output(['nm', '-uj', binary], text=True)
        assert '_dlsym' in imports and b'IORegistryEntrySetCFProperties' in binary.read_bytes()
        assert all(name not in imports for name in ('_method_setImplementation',
                   '_CVPixelBufferCreate', '_CMSampleBufferCreate', '_CVPixelBufferPoolCreatePixelBuffer'))
        cdhash = USERS['sign_4k'](binary, 'org.unixnu.plr.camera')
        config = media / 'vcp_hevc.cfg'
        shutil.copyfile(NUWA / 'camera/vcp_hevc.cfg', config)
        config.chmod(0o644)
        manifest = tmp / 'camera-trust.json'
        manifest.write_text(json.dumps({
            'cdhashes': {HAL: cdhash}, 'target': USERS['TRIPLE'],
            'files': {str(p.relative_to(tmp)): sha256(p) for p in sorted([*media.iterdir(), *d74.iterdir()])},
            'source': sha256(src), 'sensor_streaming': False, 'torch_write_default': False,
        }, indent=2) + '\n')
        # Refuse unrelated files or symlinks in the two managed staging directories.
        for directory in (media, d74):
            dest = output / directory.name
            assert not dest.is_symlink()
            dest.mkdir(exist_ok=True)
            assert {p.name for p in dest.iterdir()} <= {p.name for p in directory.iterdir()}
        for directory in (media, d74):
            for p in directory.iterdir():
                p.replace(output / directory.name / p.name)
        manifest.replace(output / manifest.name)
    print(f'PLR camera {HAL} CDHash={cdhash} D74=13 enumeration only, PMIC writes off by default')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=STAGE)
    build(parser.parse_args().output)
