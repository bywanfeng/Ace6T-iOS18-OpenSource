#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Verify D74AP 22G100 raw APFS images or R55 full74 media. No mounts, network or USB.

Optional restore consumes only the independently compressed frame segments.
Only a new output directory may be used. The source and the original boot
archives are never opened for writing.
"""
import argparse
import hashlib
import json
from pathlib import Path
import plistlib
import re
import shutil
import stat
import struct
import subprocess
import tempfile
import sys
import uuid
import zipfile

ROOT = Path(__file__).resolve().parents[1]
IPSW = ROOT / 'packages/iPhone15,3_18.6.2_22G100_Restore.ipsw'
RAW = ROOT / 'packages/d74ap/ipsw/22G100'
MEDIA = ROOT / 'work/fw-d74/out/media/PLR110'
PLAN = '9276b7e2d0e4270c4e24400727a27646450c29f0438ef4e12063cc16be58beb0'
# Component, archive member, raw bytes, raw SHA-256, frame slots (stop exclusive)
VOLUMES = {
    'SystemOS': ('Cryptex1,SystemOS', '043-19185-102.dmg.aea', 4292870144,
                 'b430f1abd2a44657dd54b7f3ec5a23603a69692f66fa8f7c9489602a768fda8a', range(3, 9)),
    'OS': ('OS', '043-19426-102.dmg.aea', 8170504192,
           '7c71d87a4b9c83ee759b9c62868483e7aa48645c6805146f6659e0c20bfe5834', range(11, 38)),
}


def require(ok, detail):
    if not ok:
        raise ValueError(detail)


def check_file(path, size, sha):
    info = path.lstat()
    require(stat.S_ISREG(info.st_mode) and info.st_size == size, f'{path.name}: type or length')
    with path.open('rb') as f:
        require(hashlib.file_digest(f, 'sha256').hexdigest() == sha, f'{path.name}: SHA-256')


def manifest(path):
    check_file(path, 9312270690, '3dfd375a04461c8daf75f8ff2157f9da385864d3cf1e978c1ce9678188295f8c')
    with zipfile.ZipFile(path) as ipsw:
        info = plistlib.loads(ipsw.read('BuildManifest.plist'))
        require(info['ProductVersion'] == '18.6.2' and info['ProductBuildVersion'] == '22G100'
                and 'iPhone15,3' in info['SupportedProductTypes'], 'product/build')
        build = next(b['Manifest'] for b in info['BuildIdentities']
                     if b['Info']['DeviceClass'] == 'd74ap' and b['Info']['RestoreBehavior'] == 'Erase'
                     and int(b['ApChipID'], 16) == 0x8120 and int(b['ApBoardID'], 16) == 14)
        for key, name, *_ in VOLUMES.values():
            require(build[key]['Info']['Path'] == name and ipsw.getinfo(name).file_size > 0, key)
    print('PASS IPSW SHA-256 and D74AP 22G100 component selection', flush=True)
    return build


def check_contents(path, name):
    sys.path.insert(0, str(ROOT / 'port-full74/device/scripts'))
    try:
        from plr_apfs_ro import APFSVolume
    finally:
        sys.path.pop(0)
    volume = APFSVolume(path)
    try:
        def inode(p):
            entry = volume.lookup(p)
            require(entry and entry[1] == 8, f'{name}: missing {p}')
            return entry[0]
        version = plistlib.loads(volume.read_file(inode('/System/Library/CoreServices/SystemVersion.plist')))
        require(version['ProductBuildVersion'] == '22G100' and version['ProductVersion'] == '18.6.2',
                name + ': unexpected system version')
        if name == 'SystemOS':
            cache = inode('/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e')
            uid = uuid.UUID(bytes=volume.read_file_range(cache, 88, 16))
            require(str(uid) == 'f4396c50-3779-3662-affa-0d6fa3e22fd5', 'unexpected dyld cache')
        else:
            inode('/Applications/Preferences.app/Info.plist')
        print('PASS read-only APFS', volume.name, version['ProductBuildVersion'], flush=True)
    finally:
        volume.fd.close()


def raw_images(folder, build):
    for name, (key, _, size, sha, _) in VOLUMES.items():
        path = folder / (name + '.raw.dmg')
        info = path.lstat()
        require(stat.S_ISREG(info.st_mode) and info.st_size == size, name + ': type or length')
        with path.open('rb') as f:
            f.seek(32)
            require(f.read(8) == b'NXSB' + struct.pack('<I', 4096), name + ': expected raw APFS')
            f.seek(0)
            a, b = hashlib.sha256(), hashlib.sha384()
            for chunk in iter(lambda: f.read(4 << 20), b''):
                a.update(chunk)
                if build:
                    b.update(chunk)
        require(a.hexdigest() == sha, name + ': SHA-256')
        if build:
            require(b.digest() == build[key]['Digest'], name + ': SHA-384 differs from BuildManifest')
        check_contents(path, name)
        print(f'PASS {name} {size} bytes APFS SHA-256 {sha}' +
              (' and BuildManifest SHA-384' if build else ''), flush=True)


def media_specs():
    # The R55 table also has two scratch allocations which are never sent.
    text = (ROOT/'work/full74/fw/PlrSpecs.inc').read_text()
    table = text[text.index('/* Derived from'):]
    require(hashlib.sha256(table.encode()).hexdigest() ==
            '68fc99b1d2fc24f603e9f47771d7ca376e0fd1185a527fff3888a5aadda32c1d',
            'expected the R55 PLR110 media table')
    rows = []
    for n, rounded, h in re.findall(r'^\{(\d+)u,(\d+)u,\{([^}]+)\}\},', table, re.M):
        digest = bytes(int(i, 16) for i in h.split(','))
        require(0 < int(n) <= 256 << 20 and int(rounded) == (int(n)+16383) & ~16383
                and len(digest) == 32, 'invalid media entry')
        rows.append((int(n), digest.hex()))
    require(len(rows) == 38 and sum(n for n, _ in rows) == 8659980407, 'wrong R55 table')
    return rows


def media(folder, plan):
    specs = media_specs()
    if plan:
        data = plan.read_bytes()
        require(hashlib.sha256(data).hexdigest() == PLAN, 'unexpected media.json')
        records = json.loads(data)
        require(len(records) == len(specs), 'wrong media.json count')
    for i, (n, digest) in enumerate(specs):
        name = f'V{i:02}.BIN'
        if plan:
            r = records[i]
            require((r['slot'], r['file'], r['n'], r['sha256']) == (i, name, n, digest), name)
        check_file(folder/name, n, digest)
    print('PASS R55 media 38/38, 8659980407 bytes, including index, proof and Data', flush=True)


def restore(folder, dest, build):
    require(not dest.exists() and not dest.is_symlink(), 'destination must be new')
    zstd = shutil.which('zstd')
    require(zstd, 'install zstd before restoring')
    require(shutil.disk_usage(dest.parent).free >= sum(v[2] for v in VOLUMES.values()), 'disk space')
    # Stage both images privately on the target filesystem. Publish after both match.
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        stage = Path(tmp)
        for name, (*_, slots) in VOLUMES.items():
            parts = [folder/f'V{i:02}.BIN' for i in slots]
            with (stage/(name+'.raw.dmg')).open('xb') as f:
                subprocess.run([zstd, '-qdc', '--', *map(str, parts)], stdout=f, check=True)
        raw_images(stage, build)
        dest.mkdir(mode=0o700)
        for p in stage.iterdir():
            p.chmod(0o600)
            p.rename(dest/p.name)
    print('Restored verified raw APFS images in', dest)


def main():
    if not __debug__:
        raise ValueError('run without -O')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--ipsw', nargs='?', const=IPSW, type=Path, help='also check local IPSW and manifest')
    parser.add_argument('--raw', nargs='?', const=RAW, type=Path, help='directory with both raw images')
    parser.add_argument('--media', nargs='?', const=MEDIA, type=Path, help='directory containing V00..V37')
    parser.add_argument('--plan', type=Path, help='also compare the original media.json to R55')
    parser.add_argument('--restore', type=Path, help='export APFS from verified --media to a new directory')
    args = parser.parse_args()
    if (args.restore or args.plan) and not args.media:
        parser.error('--restore and --plan require --media')
    if not (args.raw or args.media or args.ipsw):
        args.raw = RAW
    build = manifest(args.ipsw) if args.ipsw else None
    if args.raw:
        raw_images(args.raw, build)
    if args.media:
        media(args.media, args.plan)
    if args.restore:
        restore(args.media, args.restore, build)


if __name__ == '__main__':
    try:
        main()
    except (KeyError, OSError, ValueError, StopIteration, zipfile.BadZipFile, subprocess.CalledProcessError) as err:
        raise SystemExit(f'FAIL {err}') from None
