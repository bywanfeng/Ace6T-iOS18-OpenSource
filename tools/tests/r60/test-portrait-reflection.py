#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compare 22G100 PortraitFilters reflection with independently decoded AIR.

The local OS.raw.dmg is opened as a file. No mount, extraction onto disk, phone,
GPU, or network is needed. --target additionally links an unsigned test bundle
against the cached PM4 / Rust objects from an existing local Turnip build.
"""
import argparse
import ast
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess as sp
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
DEVICE = ROOT / 'port-full74/device'
PATCHES = DEVICE / 'patches/adrenometal'
PATCH = 'plr-portrait-reflection.patch'
SHA = '08694ce123c01a367a235bca5eed3e65e02c83419e1a4c66da1288705d2119b8'
LIB = '/System/Library/CoreImage/PortraitFilters.cifilter/portrait_filters.metallib'


def read_volume(path):
    sys.path.insert(0, str(DEVICE / 'scripts'))
    from plr_apfs_ro import APFSVolume
    volume = APFSVolume(str(path))
    data = volume.read_file(volume.lookup(LIB)[0])
    assert len(data) == 938240 and hashlib.sha256(data).hexdigest() == SHA
    return data


def modules(data):
    # Walk the function table's AIR offsets independently of RFLT and RLST.
    start, length = struct.unpack_from('<2Q', data, 24)
    code, size = struct.unpack_from('<2Q', data, 72)
    assert struct.unpack_from('<I', data, start)[0] == 135
    at = start + 4
    for _ in range(135):
        end = at + struct.unpack_from('<I', data, at)[0]
        fields = {}
        at += 4
        while data[at:at+4] != b'ENDT':
            tag, n = struct.unpack_from('<4sH', data, at)
            fields[tag] = data[at+6:at+6+n]
            at += 6 + n
        at += 4
        assert at == end and fields[b'TYPE'] == b'\x04'
        offset = struct.unpack_from('<Q', fields[b'OFFT'], 16)[0]
        n = struct.unpack('<Q', fields[b'MDSZ'])[0]
        assert n and offset + n <= size
        yield fields[b'NAME'][:-1].decode('ascii'), data[code+offset:code+offset+n]
    assert at == start + 4 + length


def read_air(pair):
    name, bitcode = pair
    # clang only decodes the module. It does not execute any shader.
    ir = sp.check_output(['xcrun', 'clang', '-Wno-override-module', '-S', '-emit-llvm',
                          '-x', 'ir', '-o', '-', '-'], input=bitcode).decode()
    assert '!air.visible =' in ir and '@'+name+'(' in ir
    result = re.findall(r'!"air.visible_output".*?!"air.arg_type_name", !"([^"]+)"', ir)
    args = re.findall(r'i32 (\d+), !"air.visible_input".*?!"air.arg_type_name", !"([^"]+)"'
                      r'.*?!"air.arg_name", !"([^"]+)"', ir)
    args.sort(key=lambda arg: int(arg[0]))
    assert len(result) == 1 and len(args) == ir.count('!"air.visible_input"') > 0
    return name, result, args


def build_patches():
    script = (DEVICE / 'scripts/build-plr-turnip.py').read_text()
    names = next(ast.literal_eval(stmt.value) for stmt in ast.parse(script).body
                 if isinstance(stmt, ast.Assign) and getattr(stmt.targets[0], 'id', '') == 'METAL_PATCHES')
    assert names.count(PATCH) == 1
    return names


def host(data, temp, env):
    patch = (PATCHES / PATCH).read_text()
    added = patch.split('+++ b/PlrPortraitReflection.h\n', 1)[1].splitlines()
    assert added[0].startswith('@@ -0,0') and all(row.startswith('+') for row in added[1:])
    header = '\n'.join(row[1:] for row in added[1:])
    # ObjC objects are tested with NSObject as base on macOS. The only omitted
    # function owns the Rust handle and is compiled with the real target below.
    assert header.count('static NBFunction *wrap(') == 1
    (temp / 'PlrPortraitReflection.h').write_text(header.split('static NBFunction *wrap(')[0]+'}\n')
    with ThreadPoolExecutor(3) as pool:
        expected = list(pool.map(read_air, modules(data)))
    assert len(set(row[0] for row in expected)) == 135
    reference = temp / 'air.json'
    reference.write_text(json.dumps(expected))
    exe = temp / 'host'
    sp.run(['xcrun', 'clang++', '-std=c++17', '-O1', '-g', '-fobjc-arc',
            '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
            '-Wall', '-Wextra', '-Werror', '-Wno-deprecated-declarations',
            '-I', temp, '-framework', 'Foundation', '-framework', 'Metal',
            HERE / 'test-portrait-reflection.mm', '-o', exe], env=env, check=True)
    sp.run([exe, reference], input=data, check=True, env=env)


def target(temp, env, patches):
    metal = temp / 'AdrenoMetal'
    metal.mkdir()
    source = ROOT / 'work/ios18/AdrenoMetal-bfb49d4'
    for name in ('NativeAdrenoMetalPlugin.mm', 'NativeBridgeMetalFrontend.mm'):
        shutil.copyfile(source / name, metal / name)
    for patch in patches:
        sp.run(['patch', '-s', '-p1', '--batch', '--fuzz=0', '-i', PATCHES / patch],
               cwd=metal, env=env, stdin=sp.DEVNULL, check=True)
    turnip = ROOT / 'work/turnip'
    build = turnip / 'build-plugin-ios18'
    # Include-only data from the original source and the generated GOP headers.
    deps = [source, build / 'src-stage/AdrenoMetal', turnip / 'Adreno740',
            turnip / 'AdrenoPM4', turnip / 'mesa/include', build / 'turnip-smoke']
    sdk = sp.check_output(['xcrun', '--sdk', 'iphoneos', '--show-sdk-path'], text=True).strip()
    identity = hashlib.sha256(b''.join(p.read_bytes() for p in sorted(metal.glob('*')))).hexdigest()
    bundle, linkmap = temp / 'isolated', temp / 'isolated.map'
    cmd = ['xcrun', 'clang++', '-target', 'arm64e-apple-ios18.0', '-isysroot', sdk,
           '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-fstack-protector-strong',
           '-DNATIVE_METAL_BUILD_ID="'+identity+'"', '-std=c++17', '-fobjc-arc',
           '-Wno-deprecated-declarations', '-bundle', *['-I'+str(d) for d in deps],
           '-x', 'objective-c++', metal / 'NativeAdrenoMetalPlugin.mm',
           metal / 'NativeBridgeMetalFrontend.mm', '-x', 'none', build / 'AdrenoPM4.o',
           build / 'libadreno_metal_bridge_pac.a', build / 'RustPacBoundary.o',
           '-Wl,-map,'+str(linkmap), '-Wl,-dead_strip', '-framework', 'Foundation',
           '-framework', 'Metal', '-framework', 'IOSurface', '-o', bundle]
    sp.run(cmd, check=True, env=env, cwd=temp)
    magic, cpu, sub, kind = struct.unpack_from('<4I', bundle.read_bytes())
    assert (magic, cpu, sub & 0xffffff, kind) == (0xfeedfacf, 0x100000c, 2, 8)
    text = linkmap.read_bytes().split(b'# Dead Stripped Symbols:')[0]
    for method in ('PlrPortraitFunction arguments', 'PlrPortraitFunction returnType',
                   'PlrPortraitArgument dataTypeDescription', 'PlrPortraitType members'):
        assert ('-[' + method + ']').encode() in text, method
    print('PASS isolated arm64e iOS plugin link, real Objective-C accessors and original bridge')


def main():
    if not __debug__:
        raise SystemExit('Tests require Python assertions')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--os-volume', type=Path, default=ROOT/'packages/d74ap/ipsw/22G100/OS.raw.dmg')
    parser.add_argument('--target', action='store_true', help='also link the local iOS plugin')
    args = parser.parse_args()
    data = read_volume(args.os_volume)
    patches = build_patches()
    with tempfile.TemporaryDirectory(prefix='plr-portrait-') as folder:
        temp = Path(folder)
        env = dict(os.environ, TMPDIR=folder, CLANG_MODULE_CACHE_PATH=str(temp/'cache'))
        host(data, temp, env)
        if args.target:
            target(temp, env, patches)


if __name__ == '__main__':
    main()
