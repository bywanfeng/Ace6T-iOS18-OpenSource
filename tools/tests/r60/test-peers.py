#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""PLR SMEM metadata guard and optional C11 dispatch comparison. No hardware access."""
import argparse
import ctypes
from hashlib import sha256
import os
from pathlib import Path
import runpy
import struct
import subprocess as sp
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
PKG = ROOT/'port-full74/device/package'
CHANNELS = {1: (428, 435), 2: (429, 443), 13: (616, 617)}  # AP out/in
RAM_BYTES, TOC = 0x200000, 0x1ff000


def board_checks(fifo, modules, board):
    get_section = fifo['section']
    check = board['check_calls']
    dtc = ROOT/'work/dtc-1.8.1'
    env = dict(os.environ, DYLD_LIBRARY_PATH=str(dtc/'libfdt'), LD_LIBRARY_PATH=str(dtc/'libfdt'))
    for name, digest in board['TREES'].items():
        tree = ROOT/name
        assert sha256(tree.read_bytes()).hexdigest() == digest
        for host, label in [(1, 'modem'), (2, 'adsp'), (13, 'wpss')]:
            node = '/soc/qcom,smp2p-'+label
            props = [a for key in ('qcom,local-pid', 'qcom,remote-pid', 'qcom,smem') for a in (node, key)]
            values = sp.check_output([dtc/'fdtget', '-t', 'u', tree, *props], env=env, text=True).split()
            tx, rx = CHANNELS[host]
            assert tuple(map(int, values)) == (0, host, rx, tx)
    # qcom,smem at +0x18,+0x1c, local/remote PID at +0x30, +0x34.
    # AP allocates +0x1c, receives +0x18 in both probe and IRQ handlers.
    smp = modules['smp2p.ko']
    data = get_section(smp, b'.rodata')
    refs = {at: offset for at, info, offset in struct.iter_unpack('<QQq', get_section(smp, b'.rela.text'))
            if info & 0xffffffff == 275}
    for site, prop in [(0x3c8, b'qcom,smem'), (0x3fc, b'qcom,local-pid'), (0x420, b'qcom,remote-pid')]:
        assert data[refs[site]:].startswith(prop+b'\0')
    check(smp, get_section, {
        0x3f0: 'of_property_read_variable_u32_array', 0x414: 'of_property_read_variable_u32_array',
        0x438: 'of_property_read_variable_u32_array', 0x760: 'qcom_smem_get',
        0xa84: 'qcom_smem_alloc', 0xab4: 'qcom_smem_get', 0xb14: 'qcom_smem_get',
        0xd64: 'qcom_smem_get',
    }, {0x3d4: 0x91006262, 0x3dc: 0x52800043, 0x404: 0x9100c262, 0x428: 0x9100d262,
        0x750: 0xb8418261, 0x754: 0xb8434260, 0xa68: 0x52802a82, 0xa74: 0xb9401c15,
        0xa78: 0xb9403416, 0xa7c: 0x2a1603e0, 0xa80: 0x2a1503e1, 0xb08: 0xb9401a81,
        0xb0c: 0xb9403680, 0xd44: 0xb9401821, 0xd48: 0xb9403660,
        0xb28: 0x7100051f, 0xb30: 0x1a9f8508})
    check(modules['qcom_glink_smem.ko'], get_section, {
        0x108: 'qcom_smem_alloc', 0x128: 'qcom_smem_get', 0x164: 'qcom_smem_alloc',
        0x184: 'qcom_smem_get', 0x48c: 'qcom_smem_get',
    }, {0x100: 0x52803bc1, 0x124: 0x52803bc1, 0x158: 0x52803be1, 0x17c: 0x52803be1,
        0x488: 0x52803c01})
    print('PASS both C11 trees and SMP2P/GLINK AP directions, 435 RX 428 TX, 443 RX 429 TX, 617 RX 616 TX')


def xbl_layout():
    """Read only two embedded C11 board trees. Never extract or invoke XBL.
    Partition offsets are deliberately synthesized by compare(), not inferred.
    """
    image = ROOT/'packages/ColorOS-C11-stock/xbl_config.img'
    if not image.exists():
        print('SKIP optional C11 XBL configuration, ordinary synthetic dispatch only')
        return None
    assert image.stat().st_size == 389120
    data = image.read_bytes()
    # PLR110 CN01 C11 OTA manifest's xbl_config new_partition_info.hash
    assert sha256(data).hexdigest() == '8af73161f2461d4dd154170792adaae28470fafd6a0bdb1f9f5df7f4972fcb29'
    dtc = ROOT/'work/dtc-1.8.1'
    env = dict(os.environ, DYLD_LIBRARY_PATH=str(dtc/'libfdt'), LD_LIBRARY_PATH=str(dtc/'libfdt'))

    def props(tree, rows, mode='x'):
        args = [k for row in rows for k in row]
        raw = sp.check_output([dtc/'fdtget', '-t', mode, '-', *args], input=tree, env=env)
        return [tuple(int(x, 16) for x in line.split()) for line in raw.splitlines()]

    layouts = []
    for pos, n in ((0x30c, 62200), (0xf604, 196112)):
        assert struct.unpack_from('>II', data, pos) == (0xd00dfeed, n)
        tree = data[pos:pos+n]
        assert props(tree, [('/sw/smem', k) for k in ('smem-vers', 'smem-toc-vers', 'smem-max-items')]) == [
            (0xc0000,), (1,), (678,)]
        rows = [(f'/sw/smem/smem-partitions/part-{i:02}', k) for i in range(1, 18)
                for k in ('host0', 'host1', 'size', 'size-cacheline', 'flags', 'exclusion-sizes')]
        parts = props(tree, rows)
        assert len(parts) == 102
        assert parts[-6:] == [(65535,), (65535,), (0,), (0,), (0,), (0, 0, 0, 0)]
        layout = []
        for i in range(16):
            (a,), (b,), (size,), (line,), (flags,), excluded = parts[6*i:6*i+6]
            assert (line, flags, excluded) == (32, 3, (0, 0, 0, 0))
            assert a != b and size > 0 and size % 4096 == 0
            layout.append((a, b, size))
        layouts.append(layout)
    a, b = layouts
    assert a == b and sum(n for _, _, n in a) == 0x1b7000
    assert [a[i] for i in (0, 5, 13)] == [(0, 2, 0x60000), (0, 1, 0x7c000), (13, 0, 0x40000)]
    assert props(tree, [('/sw/smp2p', 'max-entries')]) == [(16,)]
    for i, host, irq in [(1, 2, 3), (3, 1, 2), (5, 13, 24)]:
        glink = '/sw/glink/xport-smem-config/edge-'+str(i).zfill(2)
        smp = '/sw/smp2p/smp2p-interrupts/intr-'+str(i).zfill(2)
        assert props(tree, [(glink, k) for k in ('remote-host', 'fifo-size', 'mtu-size', 'irq-out',
                                                'custom-fifo-alloc')]) == [
            (host, 0, 0, 0), (16384,), (4096,), (irq, 0), (0,)]
        assert props(tree, [(smp, k) for k in ('dest', 'proc', 'irq')]) == [(host, 0, 0, 0), (irq,), (2,)]
    pil = '/soc/pil'
    assert props(tree, [(pil, 'AutoStartImages'), (pil, 'RetailImages')], 'bx') == [
        (0,), tuple(b'ABL\0ImageFv\0')]
    for family in ('CORE', 'FULL'):
        for image, pas, base, length in [('MODEM', 4, 0x8aa00000, 0xeb00000),
                                          ('MODEM_DTB', 0x26, 0x99500000, 0x80000)]:
            path = f'{pil}/pil_images/{family}_{image}_CFG'
            assert props(tree, [(path, k) for k in ('SubsysID', 'ResvRegionStart', 'ResvRegionSize')]) == [
                (pas,), (0, base), (0, length)]
    ssr = '/soc/ssr/ssr_subsys_config_3'
    assert props(tree, [(ssr, 'subsys_name')], 'bx') == [tuple(b'mpss\0')]
    assert props(tree, [(ssr, k) for k in ('host', 'subsys_id', 'sfr_type', 'qmi_svc_ins')]) == [
        (1,), (4,), (421,), (0x12,)]
    for suffix, ref, bit in [('err_fatal', 'err_fatal', 0), ('err_ready', 'err_ready', 1),
                             ('proxy_unvote', 'proxy_unvote', 2), ('stop_ack', 'stop_ack_bit', 3)]:
        entry = '/soc/ssr/smp2p_'+suffix
        a, b, c = props(tree, [(entry, 'phandle'), (ssr, ref), (entry, 'bit')])
        assert a == b and c == (bit,)
        assert props(tree, [(entry, 'entry_name')], 'bx') == [tuple(b'slave-kernel\0')]
    # The 235 MiB PIL reservation covers 19 MiB more than live modem memory.
    # This is a static comparison, not evidence of physical ownership.
    live = (ROOT/'device/live.dtb').read_bytes()
    bounds, ranges = props(live, [('/reserved-memory/mpss_region@8aa00000', 'reg'), ('/memory', 'reg')])
    assert bounds == (0, 0x8aa00000, 0, 0xd800000)
    assert (0, 0x98200000, 0, 0x1300000) in list(zip(*[iter(ranges)]*4))
    assert 0x8aa00000+0xeb00000 == 0x98200000+0x1300000 == 0x99500000
    print('PASS C11 XBL, v12 TOC v1, 16 private partitions and sentinel, MPSS/ADSP/WPSS, PIL and SSR')
    return layouts[0]


def oracle(fifo, module):
    """Execute only the stock TOC/partition selector and item lookup using
    synthetic immutable RAM. Internal relocations resume the pinned functions.
    Address translation returns only offsets in the local test RAM window.
    Neither physical memory nor a kernel driver is opened or touched.
    """
    from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_PROT_READ, UC_PROT_WRITE, UC_PROT_EXEC, UC_HOOK_CODE
    from unicorn.arm64_const import (
        UC_ARM64_REG_X0 as X0, UC_ARM64_REG_X1 as X1, UC_ARM64_REG_X2 as X2,
        UC_ARM64_REG_X8 as X8, UC_ARM64_REG_X19 as X19, UC_ARM64_REG_X21 as X21,
        UC_ARM64_REG_X25 as X25, UC_ARM64_REG_SP as SP, UC_ARM64_REG_PC as PC, UC_ARM64_REG_LR as LR)
    get = fifo['section']
    text = get(module, b'.text')
    syms = list(struct.iter_unpack('<IBBHQQ', get(module, b'.symtab')))
    strings = get(module, b'.strtab')
    names = [strings[s[0]:].split(b'\0', 1)[0].decode() for s in syms]
    symbols = {names[i]: s[4] for i, s in enumerate(syms) if s[5]}
    calls = {at: (names[info >> 32], syms[info >> 32][4]+offset)
             for at, info, offset in struct.iter_unpack('<QQq', get(module, b'.rela.text'))
             if info & 0xffffffff == 283}
    assert symbols['qcom_smem_get'] == 0x330 and symbols['qcom_smem_probe'] == 0x9d0
    assert calls[0x384][1] == symbols['qcom_smem_get_private'] == 0x438
    assert calls[0xfa0][1] == symbols['qcom_smem_partition_header'] == 0x12b4
    assert calls[0x12e8][0] == 'devm_ioremap_wc'
    code, stack, info, ram = 0x100000, 0x200000, 0x220000, 0x300000
    stop, frame = code+0x1ff0, stack+0xf000
    uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    uc.mem_map(code, 8192, UC_PROT_READ | UC_PROT_EXEC)
    uc.mem_map(stack, 65536, UC_PROT_READ | UC_PROT_WRITE)
    uc.mem_map(info, 4096, UC_PROT_READ | UC_PROT_WRITE)
    uc.mem_map(ram, RAM_BYTES, UC_PROT_READ)
    for lo, hi in [(0x330, 0x648), (0xecc, 0x1024), (0x12b4, 0x13bc)]:
        uc.mem_write(code+lo, text[lo:hi])

    def step(m, addr, size, unused):
        at = addr-code
        assert size == 4
        if at == 0x33c:
            # Already selected the local descriptor table. Skip .bss lookup.
            m.reg_write(X8, info)
            m.reg_write(PC, code+0x344)
        elif at in (0x384, 0xfa0):
            m.reg_write(LR, addr+4)
            m.reg_write(PC, code+calls[at][1])
        elif at == 0x12e8:
            offset, length = m.reg_read(X1), m.reg_read(X2)
            assert 4096 <= offset < TOC and 0 < length <= TOC-offset
            m.reg_write(X0, ram+offset)
            m.reg_write(LR, addr+4)
            m.reg_write(PC, addr+4)
        elif at in calls:
            raise AssertionError('unexpected external call '+hex(at))
    uc.hook_add(UC_HOOK_CODE, step)

    def select(buf):
        uc.mem_write(info, bytes(4096))
        uc.mem_write(ram, bytes(buf))
        uc.mem_write(info+0x20, struct.pack('<Q', ram+TOC))
        # Populate a deliberately conflicting *global* item 435. A selected
        # private partition must not fall back on a private lookup miss.
        uc.mem_write(info+0x28, struct.pack('<4Q', ram+0x1000, 0x1000, 64, 0x8000))
        for reg, value in [(SP, frame), (X8, 678), (X19, info), (X21, 0x388), (X25, 0x434f5424)]:
            uc.reg_write(reg, value)
        uc.emu_start(code+0xecc, code+0x1024, count=4096)
        assert uc.reg_read(PC) == code+0x1024

    def lookup(host, item):
        for reg, value in [(SP, frame), (X0, host), (X1, item), (X2, stack+32), (LR, stop)]:
            uc.reg_write(reg, value)
        uc.emu_start(code+0x330, stop, count=2048)
        assert uc.reg_read(PC) == stop
        value = uc.reg_read(X0)
        if value == (1 << 64)-2:
            return None
        assert ram <= value < ram+TOC
        return value-ram, int.from_bytes(uc.mem_read(stack+32, 8), 'little')
    return select, lookup


def compare(folder, cxx):
    board = runpy.run_path(str(HERE/'test-c11-board.py'))
    fifo = runpy.run_path(str(HERE/'test-fifo.py'))
    modules = fifo['stock_modules'](fifo['DEFAULT_IMAGE'])
    board_checks(fifo, modules, board)
    layout = xbl_layout()
    select, lookup = oracle(fifo, modules['smem.ko'])
    cpp = folder/'bridge.cpp'
    cpp.write_text('''#include "PlrSmemPeers.hpp"
extern "C" unsigned run(const uint8_t *b) {
    const auto m=plrmpss::smem::snapshot(b,0x200000);
    const auto c=plrmpss::peers::observe(b,0x200000,m);
    return c.ref | c.adsp<<4 | c.wpss<<8 | c.aitems<<12 | c.witems<<17 | m.items<<22;
}
''')
    lib = folder/'bridge.so'
    sp.run([cxx, '-std=c++17', '-shared', '-fPIC', '-O2', '-I', PKG, cpp, '-o', lib], check=True)
    read = ctypes.CDLL(str(lib)).run
    read.restype = ctypes.c_uint
    read.argtypes = [ctypes.c_void_p]
    total = 0
    for using_xbl, reverse in [(False, False), (False, True)] + ([(True, False)] if layout else []):
        for sample in range(32):
            buf = bytearray(RAM_BYTES)

            def put(at, *values):
                struct.pack_into('<'+'I'*len(values), buf, at, *values)

            def fixture(index, pos, length, pair, keys, cacheline=64):
                put(TOC+32+index*48, pos, length, 3, pair, cacheline)
                offsets = {}
                at = 32
                for item in keys:
                    size = 340 if item not in (478, 479, 480) else (32 if item == 478 else 16384)
                    padded = (size+7) & ~7
                    put(pos+at, 0xa5a5 | item << 16, padded, padded-size | (8 << 16), 0)
                    offsets[item] = pos+at+24, size
                    if item == 435:
                        put(pos+at+24, 0x504d5324, 0x101, 1, 0x10010, 1)
                        buf[pos+at+44:pos+at+56] = b'slave-kernel'
                        put(pos+at+60, 2)
                    at += 24+padded
                put(pos, 0x54525024, pair, length, at, length)
                return offsets

            put(TOC, 0x434f5424, 1, 17 if using_xbl else 4)
            other = fixture(0, 0x1000, 0x8000, 0xfffefffe, [435])
            expected = {}
            masks = {1: sample, 2: sample ^ 31, 13: (sample*7) & 31}
            rows = layout if using_xbl else [(0, k, 0x20000) for k in (2, 13, 1)]
            pos = 0x10000
            for i, (left, right, length) in enumerate(rows, 1):
                host = left or right
                if reverse:
                    left, right = right, left
                ids = []
                selected = host in CHANNELS and not (left and right)
                if selected:
                    keys = [*CHANNELS[host], 478, 479, 480]
                    ids = [key for bit, key in enumerate(keys) if masks[host] & 1 << bit]
                offsets = fixture(i, pos, length, left | right << 16, ids, 32 if using_xbl else 64)
                if selected:
                    expected[host] = offsets
                pos += length
                assert pos <= TOC
            select(buf)
            assert lookup(23, 435) == other[435]
            for host in CHANNELS:
                for item in (*CHANNELS[host], 478, 479, 480):
                    assert lookup(host, item) == expected[host].get(item), (sample, host, item)
                    total += 1
            data = (ctypes.c_uint8*RAM_BYTES).from_buffer(buf)
            assert read(ctypes.byref(data)) == (masks[2] << 12 | masks[13] << 17 | masks[1] << 22)
    cases = 96 if layout else 64
    assert total == cases*15
    print('PASS', cases, 'C11 TOC dispatch cases,', total, 'private lookups and', cases, 'global controls')


def main():
    if not __debug__:
        raise SystemExit('run without -O to preserve assertions')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--local', action='store_true', help='C11 vendor_boot, DTBs, lz4, dtc, Unicorn and optional xbl_config')
    args = parser.parse_args()
    cxx = os.environ.get('CXX', 'clang++')
    with tempfile.TemporaryDirectory(prefix='plr-peers-') as temp:
        folder = Path(temp)
        for flags in [('-O1', '-fsanitize=address,undefined', '-fno-sanitize-recover=all'), ('-O2',)]:
            exe = folder/'peers'
            sp.run([cxx, '-std=c++17', '-Wall', '-Wextra', '-Werror', '-Wshadow', '-Wconversion',
                    '-fno-exceptions', '-fno-rtti', '-I', PKG, *flags,
                    HERE/'test-peers.cpp', '-o', exe], cwd=folder, check=True)
            sp.run([exe], cwd=folder, check=True)
        if args.local:
            compare(folder, cxx)


if __name__ == '__main__':
    main()
