#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Static cross-checks for PLR110 C11 and host-only consistency tests for proposed leases.
Nothing in this module requests a region, maps firmware, calls SCM or grants ownership.
"""
from hashlib import sha256
from itertools import combinations
import os
from pathlib import Path
import re
import runpy
import struct
import subprocess as sp
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT/'tools'))
from plr_c11_memory import REGIONS, MODULE_HASH, vendor_descriptor

MODULES = {
    'mdt_loader.ko': '6134c17917dcaf53268c86ca9521a154b84e8ea4fec72ad83c8dd3eaf24ae337',
    'qcom-scm.ko': '924d885e3d5989cb3346a1b6c0925d75689884cad6295a77db4d3f074e4eea9f',
    'qcom_q6v5.ko': '72a4a5c0ad92bd518074832106e8aa4d25a8b891eace888296a273d910f7f951',
    'qcom_q6v5_pas.ko': MODULE_HASH,
    'msm_sharedmem.ko': '0541cf58183bb4e8f2f5e622d8b1e735f6bbbeb9998b496820434b0853998c66',
}
TREES = {
    'device/live.dtb': '201ae28584eec500a306f1048991a139e1fe5d30a8cd9f0677e42a27d524c36b',
    'work/trees/selected.dtb': '746a349d2b223e4767e90b22c7bc2462e8f6a33a861643b400e0d983215b8b61',
}
PAGE = 4096
LEASES = {'dtb': PAGE, 'main': 2*PAGE, 'rmtfs': 4 << 20}
RESERVED = [(0x81d00000, 0x200000), (0x84a00000, 0x5f80000), (0x8aa00000, 0x1a400000)]


def consistent(requests, before, after, assigned, audio, exclusions):
    """Necessary evidence, never proof. Half-open intervals encoded as (start, bytes).
    before/after are disjoint sets of *relevant* conventional/reserved EFI descriptors.
    assigned comes from the separate per-owner allocation receipts.
    """
    def valid(pair):
        start, size = pair
        return (start >= 0x80000000 and size > 0 and start+size <= 1 << 32 and
                start % PAGE == 0 and size % PAGE == 0)

    def separate(a, b):
        return a[0]+a[1] <= b[0] or b[0]+b[1] <= a[0]

    def contains(desc, requested):
        return desc[0] <= requested[0] and sum(requested) <= sum(desc)

    if (requests.keys() != LEASES.keys() or assigned != requests or not audio or
            not valid(audio) or audio[1] != 3 << 20 or not before or not after):
        return False
    for group in (before, after, list(requests.values())):
        if not all(map(valid, group)) or not all(separate(a, b) for a, b in combinations(group, 2)):
            return False
    if not all(map(valid, exclusions)):
        return False
    for key, value in requests.items():
        if value[1] != LEASES[key] or not all(separate(value, r) for r in [audio, *RESERVED, *exclusions]):
            return False
        if not all(any(contains(desc, value) for desc in group) for group in (before, after)):
            return False
    return True


def lease_tests(extra=()):
    # Synthetic coordinates only. They are neither candidates nor observed free space.
    arena = 0xec000000
    req = {'dtb': (arena, PAGE), 'main': (arena+PAGE, 2*PAGE), 'rmtfs': (arena+3*PAGE, 4 << 20)}
    origin = [(arena, 8 << 20)]
    final = [(arena, 3*PAGE + (4 << 20))]
    audio = (arena+(16 << 20), 3 << 20)
    assert consistent(req, origin, final, req, audio, extra)
    assert consistent(req, origin, list(req.values()), req, audio, extra)
    bad = [
        ({}, origin, final, req, audio, []), (req, [], final, req, audio, []),
        (req, origin, [], req, audio, []), (req, origin, final, {}, audio, []),
        (req, origin, final, req, None, []), (req, origin, final, req, (arena, 3 << 20), []),
        (req, origin, final, req, audio, [(arena+PAGE, PAGE)]),
        (req, origin*2, final, req, audio, []), (req, origin, final*2, req, audio, []),
        (req, origin, [(arena, final[0][1]-PAGE)], req, audio, []),
        (req, [(arena+PAGE, 8 << 20)], final, req, audio, []),
    ]
    for label, (addr, length) in req.items():
        for wrong in [(addr+1, length), (addr, length+PAGE), (0, length),
                      ((1 << 32)-length+PAGE, length), (arena+2*PAGE, length)]:
            invalid = {**req, label: wrong}
            bad.append((invalid, origin, final, invalid, audio, []))
        for start, _ in RESERVED:
            invalid = {**req, label: (start, length)}
            bad.append((invalid, origin+[(start, length)], final+[(start, length)], invalid, audio, []))
    for start, length in extra:
        invalid = {**req, 'dtb': (start, PAGE)}
        # A claimed transition from conventional to reserved does not override a
        # conflicting static reservation, even when the owner receipt matches.
        bad.append((invalid, origin+[(start, PAGE)], final+[(start, PAGE)], invalid, audio, extra))
    for i, args in enumerate(bad):
        assert not consistent(*args), i
    print('synthetic lease consistency tests', 2, 'accepted,', len(bad), 'rejected')


def board_tree(tree):
    dtc = ROOT/'work/dtc-1.8.1'
    env = dict(os.environ, DYLD_LIBRARY_PATH=str(dtc/'libfdt'), LD_LIBRARY_PATH=str(dtc/'libfdt'))

    def get(node, prop, string=False):
        val = sp.check_output([dtc/'fdtget', '-d', 'absent', '-t', 's' if string else 'x',
                               tree, node, prop], text=True, env=env).strip()
        return val if string or val == 'absent' else tuple(int(x, 16) for x in val.split())

    def symbol(name):
        return get('/__symbols__', name, True)

    def phandle(name):
        handle, = get(symbol(name), 'phandle')
        return handle

    mss = symbol('modem_pas')
    assert get(mss, 'compatible', True) == 'qcom,alor-modem-pas'
    assert get(mss, 'firmware-name', True) == 'modem.mdt modem_dtb.mdt'
    assert get(mss, 'clocks') == (phandle('rpmhcc'), 0) and get(mss, 'clock-names', True) == 'xo'
    assert get(mss, 'reg-names', True) == 'cx mx'
    for supply, alias, resource, level in [('cx', 'VDD_CX_LEVEL', 'cx.lvl', 0x180),
                                           ('mx', 'VDD_MODEM_LEVEL', 'mss.lvl', 0x140)]:
        assert get(mss, supply+'-supply') == (phandle(alias),)
        assert get(mss, supply+'-uV-uA') == (level, 100000)
        provider = symbol(alias).rsplit('/', 1)[0]
        assert get(provider, 'compatible', True) == 'qcom,rpmh-arc-regulator'
        assert get(provider, 'qcom,resource-name', True) == resource
    mc, noc = phandle('mc_virt'), phandle('aggre2_noc')
    assert get(mss, 'interconnects') == (mc, 3, mc, 0x200, noc, 0x2d, mc, 0x200)
    assert get(mss, 'interconnect-names', True) == 'rproc_ddr crypto_ddr'
    assert get(mss, 'qcom,qmp') == (phandle('aoss_qmp'),)
    assert get(symbol('aoss_qmp'), 'reg') == (0, 0xc300000, 0, 0x400)
    order = ('mpss_mem', 'q6_mpss_dtb_mem', 'system_cma', 'dsm_partition_1_mem', 'dsm_partition_2_mem')
    assert get(mss, 'memory-region') == tuple(map(phandle, order))
    assert get(symbol(order[-1]), 'status', True) == 'disabled'
    assert get(symbol('system_cma'), 'size') == (0, 0x2400000)
    for name, (base, n) in {**REGIONS, 'gpu_microcode_mem': (0x9959a000, 0x2000)}.items():
        assert get(symbol(name), 'reg') == (0, base, 0, n), name
    assert sum(REGIONS['ipa_gsi_mem']) == 0x9959a000
    sharing = '/soc/qcom,rmtfs_sharedmem@0'
    assert get(sharing, 'compatible', True) == 'qcom,sharedmem-uio'
    assert get(sharing, 'reg') == (0, 0, 0, LEASES['rmtfs']) and get(sharing, 'qcom,client-id') == (1,)
    for option in ('qcom,guard-memory', 'qcom,vm-nav-path'):
        assert get(sharing, option) == 'absent'
    # Exclude even disabled static ranges. Absence of reg never implies a free range.
    names = sp.check_output([dtc/'fdtget', '-l', tree, '/reserved-memory'], text=True, env=env).splitlines()
    props = [x for n in names for x in ('/reserved-memory/'+n, 'reg')]
    values = sp.check_output([dtc/'fdtget', '-t', 'x', '-d', 'absent', tree, *props],
                             text=True, env=env).splitlines()
    assert len(names) == len(values) == 69
    excluded = set()
    for row in values:
        if row == 'absent':
            continue
        hi, addr, upper, size = (int(x, 16) for x in row.split())
        if not hi and addr >= 0x80000000 and size:
            assert not upper and addr+size <= 1 << 32
            excluded.add((addr, size))
    assert len(excluded) == 55
    print(tree.name, 'matched order, cx.lvl/mss.lvl, interconnects, GPU boundary, dynamic RMTFS')
    return excluded


def check_calls(elf, section, expected, words=None):
    # Exact module pin plus external relocation targets, never branch into code.
    symbols = list(struct.iter_unpack('<IBBHQQ', section(elf, b'.symtab')))
    strings, text = section(elf, b'.strtab'), section(elf, b'.text')
    calls = {at: strings[symbols[info >> 32][0]:].split(b'\0', 1)[0].decode()
             for at, info, _ in struct.iter_unpack('<QQq', section(elf, b'.rela.text'))
             if info & 0xffffffff == 283}
    for at, want in expected.items():
        assert calls.get(at) == want, (hex(at), want)
    for at, word in (words or {}).items():
        assert struct.unpack_from('<I', text, at) == (word,), hex(at)


def check_board(image, archive=None):
    common = runpy.run_path(str(HERE/'test-fifo.py'))
    modules = common['stock_modules'](image, MODULES)
    section = common['section']
    pas = modules['qcom_q6v5_pas.ko']
    desc = vendor_descriptor(pas)
    assert (desc['assign_index'], desc['assign_count'], desc['vmid'], desc['shared'],
            desc['dma_bits']) == (3, 1, 15, False, 32)
    check_calls(pas, section, {
        0x4c4: 'rproc_coredump_set_elf_info', 0x2cd0: 'qcom_mdt_pas_init',
        0x2cfc: 'qcom_mdt_load_no_init', 0x17f0: 'qcom_q6v5_prepare',
        0x1940: 'qcom_scm_assign_mem', 0x1b8c: 'icc_set_bw',
        0x1bb8: 'qcom_scm_pas_auth_and_reset', 0x1d24: 'qcom_mdt_pas_init',
        0x1d4c: 'qcom_mdt_load_no_init', 0x203c: 'qcom_scm_pas_auth_and_reset',
        0x2084: 'qcom_q6v5_wait_for_start', 0x20ac: 'qcom_scm_pas_metadata_release',
        0x1718: 'qcom_scm_pas_metadata_release',
    }, {0x1d20: 0x394c8266, 0x2ccc: 0x394c82a6})  # ldrb w6 from +0x320 at both init sites
    q6 = modules['qcom_q6v5.ko']
    check_calls(q6, section, {0x564: 'icc_set_bw', 0x588: 'qmp_send', 0x5a8: 'enable_irq'})
    ro = section(q6, b'.rodata')
    assert ro[0x50c:].split(b'\0', 1)[0] == b'{class: image, res: load_state, name: %s, val: %s}'
    assert ro[0x836:].startswith(b'on\0')
    mdt = modules['mdt_loader.ko']
    check_calls(mdt, section, {0x4e4: 'qcom_mdt_read_metadata', 0x51c: 'qcom_scm_pas_init_image',
                                0x544: 'qcom_scm_pas_mem_setup'})
    check_calls(modules['qcom-scm.ko'], section, {0x1fe4: 'dma_alloc_attrs'})
    shared = modules['msm_sharedmem.ko']
    ro = section(shared, b'.rodata')
    for off, prop in [(0x55c, b'qcom,client-id'), (0x379, b'qcom,guard-memory'),
                      (0x25f, b'qcom,vm-nav-path')]:
        assert ro[off:].split(b'\0', 1)[0] == prop
    check_calls(shared, section, {0xe4: 'dma_alloc_attrs', 0x2f8: 'qcom_scm_assign_mem',
                                  0x36c: '__uio_register_device'}, {
        # Source mask 8. client-id 1, no nav property. Two VMID/permission pairs (3,6), (15,6).
        0x1b4: 0x52800109, 0x1bc: 0x7100051f, 0x1c4: 0x54000b21, 0x1c8: 0xb5000160,
        0x250: 0xd2800068, 0x254: 0x528001e9, 0x258: 0x52800044, 0x25c: 0xf2c000c8,
        0x260: 0xb9000809, 0x268: 0xf9000008, 0x26c: 0x91003008,
        0x2e0: 0x528000c9, 0x2f4: 0xb9000109, 0x30c: 0x31005aff,  # cmn w23,#22
    })
    excluded = set()
    for name, pin in TREES.items():
        tree = ROOT/name
        assert sha256(tree.read_bytes()).hexdigest() == pin, name
        excluded.update(board_tree(tree))
    mu = ROOT/'work/full74/uefi/mu/Platforms/OnePlus/macanPkg/Library/MemoryMapLib/MemoryMapLib.c'
    rows = {name: (int(start, 16), int(n, 16)) for name, start, n in re.findall(
        r'\{"([^"]+)",\s*(0x[\da-fA-F]+),\s*(0x[\da-fA-F]+),\s*AddMem,.*?\bReserv,', mu.read_text())}
    assert [rows[key] for key in ('SMEM', 'DSM', 'PIL_Reserved')] == RESERVED
    # Conservative union over Mu's declared low DDR entries, including its own heaps.
    windows = [(int(start, 16), int(n, 16)) for start, n in re.findall(
        r'\{"[^"]+",\s*(0x[\da-fA-F]+),\s*(0x[\da-fA-F]+),\s*(?:AddMem|NoHob),', mu.read_text())
        if 0x80000000 <= int(start, 16) < 1 << 32]
    assert len(windows) == 48
    excluded.update(windows)
    assert len(excluded) == 77
    lease_tests(sorted(excluded))
    if archive:
        # Only fixed allocation metadata is consumed. No serial or radio log output.
        firmware = (archive/'firmware.log').read_bytes()
        allocated = [tuple(int(x, 16) for x in fields) for fields in re.findall(
            rb'Memory Allocation (0x[\da-fA-F]+) (0x[\da-fA-F]+) - (0x[\da-fA-F]+)', firmware)]
        assert (0, 0x84a00000, 0x8a97ffff) in allocated
        pil = sum(a < 0xa4e00000 and b >= 0x8aa00000 for _, a, b in allocated)
        print('firmware allocation entries', len(allocated), 'DSM observed, PIL overlaps', pil,
              'no final map or ownership inferred')
    print('C11 module pins and board call sites verified statically, no SCM or remoteproc execution')
    return mdt, section


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('Run without -O')
    lease_tests()
