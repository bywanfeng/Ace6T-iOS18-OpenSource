#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""RAM-only MPSS regression. --local adds the pinned control path and C11 oracle.

For --local use work/venv/bin/python with Unicorn 2, lz4 on PATH, the matching
C11 stock vendor_boot.img and the same board/Pong sources as the R59 tests.
No image mounts, module loading, FIFO resets or phone access. Stock partition
bytes stay in memory. The emulator executes only the read-only private lookup.
"""
import argparse
import ctypes
from hashlib import sha256
import os
from pathlib import Path
import random
import struct
import subprocess as sp
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
HERE = Path(__file__).resolve().parent
DEVICE = ROOT/'port-full74/device'
PKG = DEVICE/'package'
DEFAULT_IMAGE = ROOT/'packages/ColorOS-C11-stock/vendor_boot.img'
# PLR110 CN01 C11 OTA new_partition_info.hash, metadata 812d5102...ce29807
BOOT_SHA = '1c4857f15ea2fcc950fe74484ba663662c69294068d8c3a1ceb580c56db35de2'
MODULES = {
    'smem.ko': '5388d38ca6ee6a3ef8a4db4cb7e7f225bd3c0a9dcefe1c8829f32ad486912559',
    'smp2p.ko': 'aea26d6fa5e1e0852c12d27b6e29f6698483282e1017788199e9fef5eaa7319a',
    'qcom_glink_smem.ko': 'd57ab248d39431d6f629a96f91a78d2c09de22d990053beea5f2b5fe0805a48c',
}


def stock_modules(path, pins=MODULES):
    assert path.is_file() and path.stat().st_size == 100663296
    image = path.read_bytes()
    assert sha256(image).hexdigest() == BOOT_SHA
    magic, version, page, _, _, n = struct.unpack_from('<8s5I', image)
    assert (magic, version, page) == (b'VNDRBOOT', 4, 4096)
    archive = sp.check_output(['lz4', '-q', '-d', '-c', '-'], input=image[page:page+n])
    pos, found = 0, {}
    while pos+110 <= len(archive):
        if not archive[pos]:
            pos += 1
            continue
        assert archive[pos:pos+6] == b'070701'
        fields = [int(archive[pos+6+i*8:pos+14+i*8], 16) for i in range(13)]
        end = pos+110+fields[11]
        assert fields[11] and end <= len(archive) and not archive[end-1]
        path = archive[pos+110:end-1].decode()
        body = (end+3) & ~3
        stop = body+fields[6]
        assert stop <= len(archive)
        name = path.split('/')[-1]
        if name in pins and path == 'lib/modules/'+name:
            assert name not in found
            found[name] = archive[body:stop]
            assert sha256(found[name]).hexdigest() == pins[name]
        pos = (stop+3) & ~3
    assert found.keys() == pins.keys()
    return found


def section(elf, name):
    assert elf[:6] == b'\x7fELF\x02\x01' and struct.unpack_from('<H', elf, 18)[0] == 183
    table = struct.unpack_from('<Q', elf, 40)[0]
    size, count, names = struct.unpack_from('<3H', elf, 58)
    assert size == 64 and names < count and table+size*count <= len(elf)

    def get(index):
        key, _, _, _, pos, n = struct.unpack_from('<2I4Q', elf, table+size*index)
        return key, elf[pos:pos+n]

    strings = get(names)[1]
    for index in range(count):
        key, raw = get(index)
        if strings[key:].split(b'\0', 1)[0] == name:
            return raw
    raise AssertionError(name)


def linux_private_get(elf):
    from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_PROT_READ, UC_PROT_WRITE, UC_PROT_EXEC
    from unicorn.arm64_const import (
        UC_ARM64_REG_X0 as X0, UC_ARM64_REG_X1 as X1, UC_ARM64_REG_X2 as X2,
        UC_ARM64_REG_X3 as X3, UC_ARM64_REG_LR as LR, UC_ARM64_REG_SP as SP, UC_ARM64_REG_PC as PC,
    )
    text = section(elf, b'.text')
    symbols, strings = section(elf, b'.symtab'), section(elf, b'.strtab')
    entry, = [value for key, _, _, _, value, _ in struct.iter_unpack('<IBBHQQ', symbols)
              if strings[key:].split(b'\0', 1)[0] == b'qcom_smem_get_private']
    assert entry == 0x438
    code, stack, info, ram = 0x100000, 0x200000, 0x220000, 0x300000
    end = code+0x7000
    machine = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    machine.mem_map(code, 0x8000, UC_PROT_READ | UC_PROT_EXEC)
    machine.mem_write(code, text)
    machine.mem_map(stack, 0x10000, UC_PROT_READ | UC_PROT_WRITE)
    machine.mem_map(info, 0x1000, UC_PROT_READ)
    machine.mem_map(ram, 0x200000, UC_PROT_READ)

    def load(data, start, length):
        # x1 points at the selected AP/MPSS private partition descriptor.
        machine.mem_write(info+0x100, struct.pack('<4Q', ram+start, 0, 64, length))
        machine.mem_write(ram+start, bytes(data[start:start+length]))

    def lookup(item):
        for reg, value in ((SP, stack+0xf000), (LR, end), (X0, info), (X1, info+0x100),
                           (X2, item), (X3, stack+32)):
            machine.reg_write(reg, value)
        machine.mem_write(stack+32, b'\xff'*8)
        machine.emu_start(code+entry, end, count=1500)
        assert machine.reg_read(PC) == end
        addr = machine.reg_read(X0)
        if addr == (1 << 64)-2:  # -ENOENT
            return None
        assert ram <= addr < ram+0x200000
        return addr-ram, int.from_bytes(machine.mem_read(stack+32, 8), 'little')
    return load, lookup


def fixture(ids, reverse, load, rng, cached=False):
    buf = bytearray(0x200000)
    toc, start, length = 0x1ff000, 0x10000, 0x20000
    pair = 1 if reverse else 0x10000

    def put(pos, *values):
        struct.pack_into('<'+'I'*len(values), buf, pos, *values)

    def inbound(pos):
        put(pos, 0x504d5324, 0x101, 1, 0x10010, 1)
        buf[pos+20:pos+32] = b'slave-kernel'
        put(pos+36, 2)

    put(toc, 0x434f5424, 1, 2)
    put(toc+32, 0x1000, 0x4000, 0, 0xfffefffe, 64)
    put(toc+80, start, length, 0, pair, 64)
    sizes = {428: 340, 435: 340, 478: 32, 479: 16384, 480: 16384}
    offsets, at = {}, 32
    for item in ids:
        size = sizes.get(item, rng.randrange(8, 92))
        n, pad = (size+7) & ~7, rng.choice([0, 8, 16, 32])
        put(start+at, 0xa5a5 | item << 16, n, n-size | pad << 16, 0)
        at += 16+pad
        offsets[item] = start+at, size
        if item == 435:
            inbound(start+at)
        at += n
    top = length
    if cached:
        top -= 64
        put(start+top, 0xa5a5 | 435 << 16, 384, 44, 0)
        top -= 384
        offsets[435] = start+top, 340
        inbound(start+top)
    put(start, 0x54525024, pair, length, at, top)
    load(buf, start, length)
    return buf, offsets


def compare(image, out, cxx):
    modules = stock_modules(image)
    assert section(modules['smp2p.ko'], b'.rodata')[0x547:0x551] == b'qcom,smem\0'
    load, lookup = linux_private_get(modules['smem.ko'])
    lib = out/'snapshot.dylib'
    sp.run([cxx, '-std=c++17', '-O2', '-dynamiclib', '-I', PKG, HERE/'test-fifo-bridge.cpp',
            '-o', lib], check=True)
    read = ctypes.CDLL(str(lib)).readsnapshot
    read.restype = ctypes.c_uint
    read.argtypes = [ctypes.c_void_p, ctypes.c_uint]

    def snapshot(buf):
        view = (ctypes.c_uint8*len(buf)).from_buffer(buf)
        return read(ctypes.byref(view), len(buf))

    keys, rng = (428, 435, 478, 479, 480), random.Random(59)
    for i in range(8):
        for mask in range(32):
            ids = [k for bit, k in enumerate(keys) if mask & 1 << bit]
            ids += rng.sample(range(64, 250), rng.randrange(0, 18))
            rng.shuffle(ids)
            buf, offsets = fixture(ids, i & 1, load, rng)
            for item in keys:
                assert lookup(item) == offsets.get(item)
            expect = (mask << 8) | (0x01020000 if mask & 2 else 6)
            assert snapshot(buf) == expect
    buf, offsets = fixture([478, 479], False, load, rng, cached=True)
    assert lookup(435) == offsets[435] and snapshot(buf) == 0xc0a
    print('PASS C11 private SMEM lookup vs native observer, 256 layouts, 1280 probes, cached-only=10')


def main():
    if not __debug__:
        raise SystemExit('Tests require Python assertions')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--local', action='store_true')
    parser.add_argument('--vendor-boot', type=Path, default=DEFAULT_IMAGE)
    parser.add_argument('--pong', type=Path, default=ROOT/'work/r58-scratch/bridge/sources/pong')
    args = parser.parse_args()
    cxx = os.environ.get('CXX', 'clang++')
    flags = ['-O1', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
             '-fno-sanitize-recover=all']
    with tempfile.TemporaryDirectory(prefix='plr-fifo-') as folder:
        out = Path(folder)
        source = (PKG/'PlrMpssPong.hpp').read_text()
        first = source.index('    static bool validWire(')
        last = source.index('    bool attach(', first)
        (out/'valid-wire.inc').write_text(source[first:last])
        build = [cxx, '-std=c++17', '-fno-exceptions', '-fno-rtti', *flags, '-I', out, '-I', PKG,
                 HERE/'test-fifo.cpp', '-o', out/'test']
        sp.run(build, check=True)
        sp.run([out/'test'], check=True)
        if not args.local:
            return
        for script, extra in [('plr_mpss_link.py', []), ('plr_mpss_pong.py', ['--source', args.pong])]:
            sp.run([sys.executable, '-B', DEVICE/'scripts'/script, '--stage', out, *extra], check=True)
        core = (out/'PlrMpssGlink.c').read_text()
        assert 'barrier();\n    rx_peek(&g->rx, 0, m, 8);' in core
        assert 'barrier();\n    uint32_t head = *f->head;' in core
        sp.run([os.environ.get('CC','clang'), '-std=c11', *flags, '-c', out/'PlrMpssGlink.c',
                '-o', out/'core.o'], check=True)
        sp.run([*build, '-DPLR_TEST_PINNED', out/'PongModemQrtr.cpp', out/'core.o'], check=True)
        sp.run([out/'test'], check=True)
        compare(args.vendor_boot, out, cxx)


if __name__ == '__main__':
    main()
