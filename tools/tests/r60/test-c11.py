#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Host-only PLR58OFF and C11 board checks. No mounting, flashing, firmware execution or device IO."""
import argparse
from hashlib import sha256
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
DEVICE = ROOT/'port-full74/device/package'
DEFAULT_ADSP = ROOT/'work/board/pinned/UniXNU-ace6t-ios27/board/package/Adsp'
DEFAULT_BUNDLE = ROOT/'work/r58-scratch/firmware/c0ad076a45bd7ed6/PLR58OFF.bin'
PARSER = {
    'QcomMdt.c': 'd1060bfabb94341db57767e7d52c0cad015a857d5fe9b9f047864fa9d0f33a3c',
    'QcomMdt.h': '7fad5361ac150c7211796d7b96af552f0e5772fdee39b74aa75acd8c52b6f75e',
}
OFFLINE = '-DPLR_C11_MDT_OFFLINE=1'
sys.path.insert(0, str(ROOT/'tools'))
from plr_c11_memory import BUNDLE_BYTES, LAYOUT, NAMES, REGIONS, validate_bundle


def target(folder, adsp, recipe):
    """Read the pinned parser's C recipe. Redirect every output to the temporary directory."""
    if not recipe:
        resolved = json.loads((ROOT/'port-full74/resolved.json').read_text())
        recipe = Path(resolved['output'])/'tree/build/plr-touch/build.json'
    config = json.loads(recipe.read_text())
    records = config['records']
    assert not any('PlrC11Mdt' in str(row) for row in records)
    record, = [row for row in records if row.get('source', '').endswith('/QcomMdt.c')]
    command = [str(Path(record['recipe']).parent) if a == '.' else a for a in record['args']]
    assert command[1] == '-xc' and Path(command[2]).resolve() == adsp/'QcomMdt.c'
    assert command[3] == '-o' and command.count('-o') == 1 and '-c' in command
    assert command[command.index('-arch')+1] == 'arm64e'
    assert not any(a.startswith(('-M', '-fmodule', '-serialize', '-save', '-fprofile',
                                 '-fcoverage', '-index', '-emit', '@', '-fplugin', '-MJ'))
                   for a in command)
    clang = Path(sp.check_output(['xcrun', '--find', 'clang'], text=True).strip())
    assert Path(command[0]).resolve() == clang.resolve()
    command += [OFFLINE, '-I'+str(adsp), '-Werror']
    objects = []
    for source in (adsp/'QcomMdt.c', DEVICE/'PlrC11Mdt.c'):
        obj = folder/(source.stem+'.o')
        command[2], command[4] = str(source), str(obj)
        sp.run(command, cwd=folder, check=True)
        objects.append(obj)
    combined = folder/'cold-plan.o'
    sp.run(['xcrun', 'ld', '-r', '-arch', 'arm64e', '-platform_version', 'ios', '18.6', '18.6',
            '-o', combined, *objects], cwd=folder, check=True)
    external = set(sp.check_output(['xcrun', 'nm', '-u', combined], text=True).split())
    assert external <= {'___stack_chk_fail', '___stack_chk_guard', '_bzero', '_memcpy', '_memset'}, external
    assert ' T _plr_c11_plan' in sp.check_output(['xcrun', 'nm', combined], text=True)
    print('isolated arm64e object and partial link passed, remaining externals', sorted(external))


def linux_size(module, section):
    # Execute only the read-only AArch64 size function in a synthetic address space.
    # No modem payload, driver code outside this leaf or owner interface is mapped.
    from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_PROT_READ, UC_PROT_EXEC
    from unicorn.arm64_const import (
        UC_ARM64_REG_X0 as X0, UC_ARM64_REG_LR as LR, UC_ARM64_REG_PC as PC)
    text = section(module, b'.text')
    symbols, strings = section(module, b'.symtab'), section(module, b'.strtab')
    (entry, size), = [(value, n) for key, _, _, _, value, n in struct.iter_unpack('<IBBHQQ', symbols)
                      if strings[key:].split(b'\0', 1)[0] == b'qcom_mdt_get_size']
    assert (entry, size) == (4, 140)

    def evaluate(metadata):
        machine = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        pc, base, info = 0x10000, 0x30000, 0x50000
        machine.mem_map(pc, 0x1000, UC_PROT_READ | UC_PROT_EXEC)
        machine.mem_write(pc, text[entry:entry+size])
        machine.mem_map(info, 0x1000, UC_PROT_READ)
        machine.mem_map(base, 0x2000, UC_PROT_READ)
        machine.mem_write(base, bytes(metadata))
        machine.mem_write(info, struct.pack('<QQ', len(metadata), base))
        machine.reg_write(X0, info)
        machine.reg_write(LR, pc+size)
        machine.emu_start(pc, pc+size, count=1200)
        assert machine.reg_read(PC) == pc+size
        return machine.reg_read(X0)
    return evaluate


def verify(blob, rows, get_size):
    files = {}
    for i, key in enumerate(NAMES):
        _, pos, n, _ = struct.unpack_from('<16sQQ32s', blob, 64+64*i)
        files[key] = memoryview(blob)[pos:pos+n]
    # Independently digest each complete address space, including untouched guard fill.
    pad = bytes([0x5a])*(1024*1024)

    def fill(h, count):
        while count > 0:
            h.update(pad[:count])
            count -= len(pad)

    assert len(rows) == 4 and rows[-1].startswith('rejections 211 ')
    for i, (name, region, _, count, minimum) in enumerate(LAYOUT):
        meta = files[name+'.mdt']
        h = sha256()
        top = loaded = zero = holes = 0
        for j in range(1, count-1):
            _, _, _, at, n, total, _, _ = struct.unpack_from('<8I', meta, 52+32*j)
            assert minimum+top <= at and n <= total
            gap = at-minimum-top
            fill(h, gap)
            holes += gap
            if n:
                src = files[name+f'.b{j:02}']
                assert n == len(src)
                h.update(src)
            else:
                assert name == 'modem' and j == 26 and total == 4096
            h.update(bytes(total-n))
            zero += total-n
            loaded += n
            top = at-minimum+total
        span = get_size(meta)
        limit = REGIONS[region][1]
        assert span == (top+4095) & ~4095 and span <= limit
        fill(h, limit-top)
        report = ['image', i, count-2, len(meta), (len(meta)+4095)//4096, loaded,
                  zero, holes, top, span, limit, h.hexdigest()]
        assert rows[i] == ' '.join(map(str, report)), name
        print(name, 'stock pages span', span, 'copied', loaded, 'zeroed', zero,
              'preserved holes', holes, 'complete range checked', limit)
    print(rows[-1])


def main():
    if not __debug__:
        raise SystemExit('Run without -O to keep all checks active')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--local', action='store_true', help='C11 firmware, DT and stock module checks')
    parser.add_argument('--target', action='store_true', help='independent arm64e object and partial link')
    parser.add_argument('--recipe', type=Path, help='local trusted plr-touch/build.json')
    parser.add_argument('--adsp', type=Path, default=DEFAULT_ADSP)
    parser.add_argument('--bundle', type=Path, default=DEFAULT_BUNDLE)
    parser.add_argument('--vendor-boot', type=Path, default=ROOT/'packages/ColorOS-C11-stock/vendor_boot.img')
    parser.add_argument('--archive', type=Path, help='optional R59 archive for reservation evidence')
    parser.add_argument('--cc', default='clang')
    args = parser.parse_args()
    if args.archive and not args.local:
        parser.error('--archive requires --local')
    if args.recipe and not args.target:
        parser.error('--recipe requires --target')
    adsp = args.adsp.resolve()
    for name, digest in PARSER.items():
        assert sha256((adsp/name).read_bytes()).hexdigest() == digest, name
    board = runpy.run_path(str(HERE/'test-c11-board.py'))
    board['lease_tests']()
    with tempfile.TemporaryDirectory(prefix='plr-c11-') as temp:
        folder = Path(temp)
        binary = folder/'test-c11'
        source = DEVICE/'PlrC11Mdt.c'
        flags = [args.cc, '-std=c11', '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-Wshadow',
                 '-Wconversion', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                 '-I'+str(adsp), '-I'+str(DEVICE)]
        deny = sp.run([*flags, '-fsyntax-only', source], cwd=folder, capture_output=True, text=True)
        assert deny.returncode and 'isolated to explicit offline builds' in deny.stderr
        libs = [] if sys.platform == 'darwin' else ['-lcrypto']
        sp.run([*flags, OFFLINE, source, HERE/'test-c11.c', adsp/'QcomMdt.c', *libs, '-o', binary],
               cwd=folder, check=True)
        sp.run([binary], cwd=folder, check=True)
        if args.local:
            assert args.bundle.is_file() and args.bundle.stat().st_size == BUNDLE_BYTES
            blob = args.bundle.read_bytes()
            validate_bundle(blob)
            module, section = board['check_board'](args.vendor_boot, args.archive)
            rows = sp.check_output([binary, args.bundle.resolve()], text=True, cwd=folder).splitlines()
            verify(blob, rows, linux_size(module, section))
        if args.target:
            target(folder, adsp, args.recipe)
    print('offline verification only, no owner, firmware transfer or hardware calls')


if __name__ == '__main__':
    main()
