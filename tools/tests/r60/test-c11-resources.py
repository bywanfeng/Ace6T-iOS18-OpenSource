#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read static C11 MPSS resource tables in memory. Never execute OTA code or issue votes."""
import argparse
from collections import deque
import ctypes
from hashlib import sha256
import lzma
import os
from pathlib import Path
import runpy
from struct import iter_unpack, unpack_from
import subprocess as sp
import sys
import tempfile
import zipfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path[:0] = [str(ROOT/'tools'), str(ROOT/'work')]
from plr_c11_memory import META_HASH
COMMON = runpy.run_path(str(HERE/'test-fifo.py'))
BOARD = runpy.run_path(str(HERE/'test-c11-board.py'))
MODULES = {
    'clk-rpmh.ko': 'c8c6cb4cbd6c9354f2a17fc02e7c8a8952d3f584f8c529dbe96b6263175b14c4',
    'qnoc-alor.ko': '70f3ffc531549e39ae5283706b4d3d13a56c9fca0a5ebacb2b3c34381363e48b',
    'msm_memshare.ko': 'c175903532d0c9fdcdfd4e6f4e92fd1eb141cfade67a59be25f34ce733ca2d03',
    'heap_mem_ext_v01.ko': 'b9d3f9af8e432ab65c087ae871447de6de336770ac7ccaabeaf7bc9f4941706b',
    'qmi_helpers.ko': 'cc6b563740604ff26235ae1c2ca24eae6e9a6747e01c3f8c637b6d45cc5a0cca',
}
AOP_SHA = '5c43bfba38e1a7fdea7088228c59a1a23e86bb8cb657bec7d99def2353669f4b'


def read_aop(path):
    import update_metadata_pb2 as ota
    # This command accepts just the C11 AOP code/data partition. Nothing is extracted to disk.
    with zipfile.ZipFile(path) as z, path.open('rb') as f:
        entry = z.getinfo('payload.bin')
        assert entry.compress_type == zipfile.ZIP_STORED
        f.seek(entry.header_offset+26)
        f.seek(sum(unpack_from('<HH', f.read(4))), 1)
        end = f.tell()+entry.file_size
        header = f.read(24)
        magic, version, n, sig = unpack_from('>4sQQI', header)
        assert (magic, version, n) == (b'CrAU', 2, 326206) and sig < 8192
        raw = f.read(n)
        assert sha256(header+raw).hexdigest() == META_HASH
        manifest = ota.DeltaArchiveManifest.FromString(raw)
        assert manifest.block_size == 4096
        base = f.tell()+sig
        p, = [p for p in manifest.partitions if p.partition_name == 'aop']
        assert p.new_partition_info.size == 356352 and p.new_partition_info.hash.hex() == AOP_SHA
        buf = bytearray()
        for op in p.operations:
            assert op.type == ota.InstallOperation.REPLACE_XZ
            assert base+op.data_offset+op.data_length <= end
            f.seek(base+op.data_offset)
            data = f.read(op.data_length)
            assert sha256(data).digest() == op.data_sha256_hash
            extent, = op.dst_extents
            assert extent.start_block*4096 == len(buf)
            chunk = lzma.decompress(data)
            assert len(chunk) == extent.num_blocks*4096
            buf.extend(chunk)
        assert len(buf) == p.new_partition_info.size and sha256(buf).hexdigest() == AOP_SHA
        return bytes(buf)


def tables(b):
    """Bind each table to an RV32 call site, not a standalone string match."""
    assert b[:6] == b'\x7fELF\x01\x01' and unpack_from('<H', b, 18)[0] == 243
    assert unpack_from('<I', b, 28) == (52,) and unpack_from('<HH', b, 42) == (32, 10)
    ph = [unpack_from('<8I', b, 52+32*i) for i in range(10)]
    assert all(ph[i][0] == 1 and ph[i][6] & 1 for i in (1, 5))
    assert ph[2][0] == 1 and ph[2][1] == 0x15000 and ph[2][4] == 0xbd20

    def word(o):
        return unpack_from('<I', b, o)[0]

    def addi(o, rd, rs):
        op = word(o)
        assert op & 0xfffff == 0x13 | (rd << 7) | (rs << 15)
        return ((op >> 20) ^ 0x800)-0x800

    def compressed_li(o, reg):
        op = word(o) & 0xffff
        assert op & 0xff83 == 0x4001 | (reg << 7)
        return (op >> 2) & 31

    def destination(o):
        op = word(o)
        assert op & 0xfff == 0xef
        imm = (op >> 31 << 20) | ((op >> 12 & 255) << 12) | ((op >> 20 & 1) << 11) | ((op >> 21 & 1023) << 1)
        return o+((imm ^ 0x100000)-0x100000)

    # Startup AUIPC/ADDI puts gp 0x800 into the AOP local data window.
    assert word(0x1002) == 0x200197
    gp = ph[2][1]+2+addi(0x1006, 3, 3)
    assert gp == 0x15800
    assert destination(0x2f3ea) == destination(0x2f418) == 0x34d16
    index = {}
    for site, slave, expected_bytes in ((0x2f3d8, 3, 600), (0x2f406, 5, 240)):
        assert ph[5][1] <= site < site+22 <= ph[5][1]+ph[5][4]
        heads = gp+addi(site, 12, 3)
        aux = gp+addi(site+4, 14, 3)
        assert compressed_li(site+8, 10) == slave
        count = compressed_li(site+12, 13)
        extent = addi(site+14, 15, 0)
        assert count == 30 and extent == expected_bytes and aux+extent == heads
        assert ph[2][1] <= aux < heads < heads+24*count <= ph[2][1]+ph[2][4]
        items = {}
        for i in range(count):
            name, _, _, addr, length, offset = unpack_from('<8s3I2H', b, heads+24*i)
            name = name.rstrip(b'\0').decode('ascii')
            assert name and name not in items and (addr >> 16) == slave
            assert offset+length <= extent
            at = aux+offset
            if slave == 3:
                assert length == (0 if i % 2 else 40) and offset == 40*((i+1)//2)
                assert name.endswith('.tmr' if i % 2 else '.lvl')
                values = unpack_from('<20H', b, at) if length else ()
            else:
                assert length == 8 and offset == 8*i
                values = unpack_from('<IHBB', b, at)  # unit, width, VCD, reserved
            items[name] = (addr, values)
        index[slave] = items
    return index[3], index[5]


def verify_levels(adsp, arc):
    # Test the same pure level lookup used by the PLR ADSP path. No cmd-db
    # header is fabricated. The source here is the static AOP data table.
    for suffix, digest in [('c', '679a55467e6ed4c7e75a8191f1d6da48637377088ef5e27879b1c99bc4a62314'),
                           ('h', '47e299744ff83989449d262f74f5dfd2ba1cdbf921b2886643735f2febb6ee21')]:
        assert sha256((adsp/('QcomRpmh.'+suffix)).read_bytes()).hexdigest() == digest

    class Resource(ctypes.Structure):
        _fields_ = [('address', ctypes.c_uint32), ('levels', ctypes.c_uint16*16),
                    ('level_count', ctypes.c_uint)]

    with tempfile.TemporaryDirectory(prefix='plr-arc-') as tmp:
        lib = Path(tmp)/'arc.so'
        sp.run(['clang', '-std=c11', '-shared', '-fPIC', '-Wall', '-Wextra', '-Werror',
                adsp/'QcomRpmh.c', '-o', lib], check=True)
        lookup = ctypes.CDLL(str(lib)).qcom_rpmh_level_index
        lookup.argtypes = [ctypes.POINTER(Resource), ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32)]
        lookup.restype = ctypes.c_int
        # Require exact, distinct supported levels. The generic helper can saturate above the maximum.
        for name, want, addr, idx in [('cx.lvl', 0x180, 0x30000, 8), ('mss.lvl', 0x140, 0x30060, 6),
                                      ('mx.lvl', 0x140, 0x30010, 8), ('xo.lvl', 0x80, 0x300e0, 3),
                                      ('lcx.lvl', 0x100, 0x30030, 6), ('lmx.lvl', 0x100, 0x30040, 6)]:
            actual, aux = arc[name]
            n = aux.index(0, 1)
            assert actual == addr and n <= 16 and all(x == 0 for x in aux[n:])
            assert sorted(set(aux[:n])) == list(aux[:n]) and aux[idx] == want
            resource, result = Resource(addr, (ctypes.c_uint16*16)(*aux[:n]), n), ctypes.c_uint32()
            assert lookup(ctypes.byref(resource), want, ctypes.byref(result)) == 0 and result.value == idx
    print('PASS C11 static AOP, 30 ARC entries and 6 exact level lookups, no live CMD-DB assumed')


class Symbols:
    """Resolve only absolute data references in pinned ELF64 modules."""
    def __init__(self, module):
        def get(name):
            return COMMON['section'](module, name)
        self.data, self.ro = get(b'.data'), get(b'.rodata')
        rows = list(iter_unpack('<IBBHQQ', get(b'.symtab')))
        names = get(b'.strtab')
        self.named = {names[s[0]:].split(b'\0', 1)[0].decode(): s[3:] for s in rows if s[0]}
        lookup = {s[:2]: name for name, s in self.named.items() if s[2]}
        self.refs = {}
        for at, info, addend in iter_unpack('<QQq', get(b'.rela.data')):
            if info & 0xffffffff == 257:
                s = rows[info >> 32]
                dest = s[3], s[4]+addend
                self.refs[at] = (lookup.get(dest), dest)

    def at(self, name):
        return self.named[name][1]

    def ptr(self, symbol, slot):
        return self.refs[self.at(symbol)+slot][0]


def topology(modules, bcm):
    clk = Symbols(modules['clk-rpmh.ko'])
    assert clk.ptr('alor_rpmh_clocks', 0) == 'pineapple_bi_tcxo'
    assert clk.ptr('pineapple_bi_tcxo', 16) == '.compoundliteral.273'
    init = clk.ptr('.compoundliteral.273', 24)
    assert init == '.compoundliteral.272'
    refs = dict((o, delta) for o, info, delta in
                iter_unpack('<QQq', COMMON['section'](modules['clk-rpmh.ko'], b'.rela.rodata'))
                if info & 0xffffffff == 257)
    assert clk.ro[refs[clk.at(init)+8]:].startswith(b'xo_pad\0')
    assert clk.ptr('alor_rpmh_clocks', 27*8) == 'clk_rpmh_xo_pad_div2'
    xo = clk.at('clk_rpmh_xo_pad_div2')
    assert clk.ro[clk.refs[xo+24][1][1]:].startswith(b'xo.lvl\0')
    assert unpack_from('<I', clk.data, xo+40) == (3,)
    noc = Symbols(modules['qnoc-alor.ko'])
    assert noc.ptr('aggre2_noc_nodes', 45*8) == 'qxm_crypto'
    assert noc.ptr('mc_virt_nodes', 3*8) == 'llcc_mc'
    assert noc.ptr('mc_virt_nodes', 512*8) == 'ebi'
    nodes, groups = {}, {}
    for name, (sec, at, size) in noc.named.items():
        if sec != 2:
            continue
        if size == 0x1c0 and not name.startswith('bcm_'):
            node, count = unpack_from('<HH', noc.data, at+0x108)
            assert count <= 128 and node not in nodes
            nodes[node] = name, unpack_from(f'<{count}H', noc.data, at+8)
        if name.startswith('bcm_') and size >= 0xb8:
            n, = unpack_from('<I', noc.data, at+0xa8)
            assert n*8+0xb0 <= size
            groups[name] = {noc.ptr(name, 0xb0+8*i) for i in range(n)}
    assert len(nodes) == 231

    def path(start):
        queue, visited = deque([[start]]), set()
        while queue:
            ids = queue.popleft()
            if ids[-1] == 512:
                return [nodes[i][0] for i in ids]
            if ids[-1] in visited or ids[-1] not in nodes:
                continue
            visited.add(ids[-1])
            queue.extend(ids+[j] for j in nodes[ids[-1]][1])
        raise AssertionError('no EBI path')

    for start, expected, resources in (
            (3, 'llcc_mc ebi', 'ACV MC0'),
            (45, 'qxm_crypto qns_a1noc_snoc qnm_aggre1_noc qns_gemnoc_sf qnm_snoc_sf qns_llcc llcc_mc ebi',
             'ACV MC0 CE0 SN2 SN0 SH1 SH0')):
        route = path(start)
        assert route == expected.split()
        matches = {name for name, group in groups.items() if group.intersection(route)}
        assert matches == {'bcm_'+x.lower() for x in resources.split()}
        for k in resources.split():
            name = 'bcm_'+k.lower()
            assert noc.ro[noc.refs[noc.at(name)][1][1]:].startswith(k.encode()+b'\0')
            assert k in bcm
    assert {k: bcm[k][1][2] for k in ('ACV', 'MC0', 'CE0', 'SN2', 'SN0', 'SH1', 'SH0')} == {
        'ACV': 13, 'MC0': 0, 'CE0': 6, 'SN2': 3, 'SN0': 3, 'SH1': 1, 'SH0': 1}
    print('PASS clk-rpmh XO parent and 231 NoC nodes, two static EBI paths, seven matched BCM resources')


# id, size in MiB, allocate-boot-time, allocate-on-request, shared
CLIENTS = {'gps': (0, 0, True, False, False), 'ftm': (2, 0, False, False, False),
           'diag': (1, 5, False, True, False), 'qmc_dma': (5, 16, False, True, True),
           'qmc_cma': (6, 4, False, True, True), 'ims_1': (7, 1, False, True, True),
           'ims_2': (8, 1, False, True, True)}


def memshare_tree(tree):
    dtc = ROOT/'work/dtc-1.8.1'
    env = dict(os.environ, DYLD_LIBRARY_PATH=str(dtc/'libfdt'), LD_LIBRARY_PATH=str(dtc/'libfdt'))

    def read(*args):
        return sp.check_output([dtc/'fdtget', *args], text=True, env=env).strip()

    def get(node, prop, string=False):
        val = read('-d', 'absent', '-t', 's' if string else 'x', tree, node, prop)
        return val if string or val == 'absent' else tuple(int(x, 16) for x in val.split())

    pool = get('/__symbols__', 'qmc_dma_mem', True)
    assert get(pool, 'compatible', True) == 'shared-dma-pool'
    assert get(pool, 'reusable') == () and get(pool, 'reg') == 'absent'
    assert get(pool, 'size') == (0, 16 << 20) and get(pool, 'alignment') == (0, 4 << 20)
    assert get(pool, 'alloc-ranges') == (0, 0, 0, 0xffffffff)
    phandle, = get(pool, 'phandle')
    mem = '/soc/qcom,memshare'
    assert get(mem, 'compatible', True) == 'qcom,memshare'
    assert set(read('-l', tree, mem).split()) == {'qcom,client_'+k for k in CLIENTS}
    for k, (client, mib, boot, request, shared) in CLIENTS.items():
        node = mem+'/qcom,client_'+k
        assert get(node, 'compatible', True) == 'qcom,memshare-peripheral'
        assert get(node, 'client_name', True) == k and get(node, 'label', True) == 'modem'
        assert get(node, 'qcom,client-id') == (client,)
        assert get(node, 'qcom,peripheral-size') == (mib << 20,)
        for prop, present in [('allocate-boot-time', boot), ('allocate-on-request', request), ('shared', shared)]:
            assert get(node, 'qcom,'+prop) == (() if present else 'absent')
        assert get(node, 'memory-region') == ((phandle,) if k == 'qmc_dma' else 'absent')
    for suffix, channel in [('qmc-dma', 'QMC_DMA_LINE'), ('qmc-cma', 'QMC_CMA_LINE'),
                            ('ims-sub-1', 'Ims_dc_sub1'), ('ims-sub-2', 'Ims_dc_sub2')]:
        node = '/soc/qcom,glinkpkt/qcom,glinkpkt-'+suffix
        assert get(node, 'qcom,glinkpkt-edge', True) == 'mpss'
        assert get(node, 'qcom,glinkpkt-ch-name', True) == channel
    BOARD['board_tree'](tree)  # includes clock/interconnect phandle identity


def memshare_modules(modules):
    section, calls = COMMON['section'], BOARD['check_calls']
    mem, heap = modules['msm_memshare.ko'], modules['heap_mem_ext_v01.ko']
    calls(mem, section, {
        0x44c: 'of_find_property', 0x518: 'of_property_read_string', 0x530: 'strcmp',
        0x698: 'of_reserved_mem_device_init_by_idx', 0xa60: 'qmi_handle_init', 0xa78: 'qmi_add_server',
        0xbe0: 'qcom_scm_assign_mem', 0x112c: 'qmi_send_response', 0x12d4: 'dma_alloc_attrs',
        0x16bc: 'qcom_scm_assign_mem', 0x16f4: 'dma_free_attrs', 0x178c: 'qmi_send_response',
        0x19e8: 'qmi_send_response',
    }, {0x458: 0xb5000380, 0x464: 0xd2800029, 0x468: 0xf2c001e9,
        0x4d0: 0xd2800049, 0x4d4: 0xd28001eb, 0x4d8: 0xf2c00069, 0x4dc: 0xf2c000cb,
        0x500: 0x528000c9, 0x560: 0xb900053f, 0xa5c: 0x52800401, 0xa6c: 0x52800681,
        0xa70: 0x52800022, 0xa74: 0x52800023})
    calls(modules['qmi_helpers.ko'], section, {}, {0xf30: 0x2a0b214a, 0x1250: 0x91001e88})

    def refs(module, name):
        symbols = list(iter_unpack('<IBBHQQ', section(module, b'.symtab')))
        names = section(module, b'.strtab')
        result = {}
        for at, info, delta in iter_unpack('<QQq', section(module, name)):
            sym = symbols[info >> 32]
            result[at] = (info & 0xffffffff, names[sym[0]:].split(b'\0', 1)[0].decode(), sym[4]+delta)
        return result

    ro = section(mem, b'.rodata')
    code = refs(mem, b'.rela.text')
    for at, name in ((0x430, b'qcom,shared'), (0x504, b'label'), (0x524, b'modem')):
        kind, _, start = code[at]
        assert kind == 275 and code[at+4][::2] == (277, start)
        assert ro[start:].startswith(name+b'\0')
    blob, indexes = section(mem, b'.data'), refs(mem, b'.rela.data')
    assert code[0xa54][::2] == (275, 0x150) and code[0xa58][::2] == (277, 0x150)
    for i, (name, length, function) in enumerate([('alloc_generic', 24, 0xf28),
                                                  ('free_generic', 1048, 0x13e4),
                                                  ('query_size', 12, 0x180c)]):
        p = 0x150+32*i
        assert unpack_from('<8I', blob, p) == (0, 0x22+i, 0, 0, length, 0, 0, 0)
        assert indexes[p+8] == (257, 'mem_'+name+'_req_msg_data_v01_ei', 0)
        assert indexes[p+24][::2] == (257, function)
    assert blob[0x1b0:0x1d0] == bytes(32)
    check_schema(heap, refs(heap, b'.rela.data'))
    print('PASS C11 Memshare service 0x34, instance 0x101, three real handler mappings and seven schemas')


def check_schema(heap, indexes):
    # The kernel representation of an address/length pair has 4 bytes of
    # padding. The nested QMI struct has 12 wire bytes. Do not infer a QRTR
    # receive limit from the size of a decoded request or its array capacity.
    sec = COMMON['section']
    blob, names = sec(heap, b'.data'), sec(heap, b'.strtab')
    byname = {names[s[0]:].split(b'\0', 1)[0].decode(): s[3:]
              for s in iter_unpack('<IBBHQQ', sec(heap, b'.symtab')) if s[0]}
    pair = 'dhms_mem_alloc_addr_info_type_v01_ei'
    assert indexes == {p: (257, pair if p in (0x238, 0x298) else 'qmi_response_type_v01_ei', 0)
                       for p in (0x198, 0x238, 0x298, 0x358, 0x418)}

    def expect(name, fields):
        if name != pair:
            name = 'mem_'+name+'_msg_data_v01_ei'
        section, start, size = byname[name]
        assert section == 3 and size == 32*(len(fields)+1)
        assert list(iter_unpack('<8I', blob[start:start+size])) == [(*f, 0, 0) for f in fields]+[(0,)*8]

    def u32(tag, at):
        return 5, 1, 4, 0, tag, at

    def optional(tag, at):
        return 1, 1, 1, 0, tag, at

    response = (9, 1, 4, 0, 2, 0)
    opt10 = [optional(16, 4), u32(16, 8)]
    expect(pair, [(6, 1, 8, 0, 0, 0), u32(0, 8)])
    expect('alloc_generic_req', [u32(i+1, i*4) for i in range(4)] +
           [optional(16, 16), (3, 1, 1, 0, 16, 17), optional(17, 18), u32(17, 20)])
    expect('alloc_generic_resp', [response, *opt10, optional(17, 12), (2, 1, 1, 0, 17, 16),
                                  (9, 64, 16, 2, 17, 24)])
    expect('free_generic_req', [(2, 1, 1, 0, 1, 0), (9, 64, 16, 2, 1, 8),
                                optional(16, 1032), u32(16, 1036), optional(17, 1040), u32(17, 1044)])
    expect('free_generic_resp', [response])
    expect('query_size_req', [u32(1, 0), *opt10])
    expect('query_size_resp', [response, *opt10])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--local', action='store_true', help='read pinned board files, vendor_boot and C11 OTA')
    args = parser.parse_args()
    if not __debug__:
        raise SystemExit('tests require Python assertions')
    if not args.local:
        print('SKIP C11 resources require --local and the matching private input files')
        return
    for name, digest in BOARD['TREES'].items():
        tree = ROOT/name
        assert sha256(tree.read_bytes()).hexdigest() == digest
        memshare_tree(tree)
    print('PASS live and selected DTB, seven modem clients, one dynamic QMC pool and four GLINK channels')
    arc, bcm = tables(read_aop(ROOT/'packages/PLR110_17.0.1.200_CN01_C11.zip'))
    verify_levels(ROOT/'work/board/pinned/UniXNU-ace6t-ios27/board/package/Adsp', arc)
    mods = COMMON['stock_modules'](COMMON['DEFAULT_IMAGE'], MODULES)
    topology(mods, bcm)
    memshare_modules(mods)


if __name__ == '__main__':
    main()
