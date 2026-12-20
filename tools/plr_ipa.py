# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Pinned C11 vendor_dlkm IPA tables. No extraction, target I/O or writes."""
from hashlib import sha256
import json
import os
from pathlib import Path
from struct import unpack_from as u
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from plr_c11_memory import check, read_partition, IMAGES

PIN = 'a0dbeda9e1d46674916ca81ca7d86bef855616d334e0ffa0d10864607fe66d55'
NAMES = {34: 'PROD', 35: 'CONS', 95: 'COAL_CONS', 104: 'LOW_LAT_PROD',
         105: 'LOW_LAT_CONS', 120: 'LOW_LAT_DATA_PROD', 121: 'LOW_LAT_DATA_CONS'}
# IPA_5_5 rows from OnePlusOSS ipa_utils.c L5540-L5651. These confirm which
# family describes the OTA, they are never substituted for extracted values.
EXPECTED = {34: (2, 11, 25, 32, 0, 2, 3), 35: (24, 1, 9, 9, 0, 2, 3),
            95: (23, 4, 8, 23, 0, 2, 3)}


def module(fs):
    # The caller has already verified the entire partition. ipam.ko uses one
    # depth-1 ext4 extent tree with sparse holes, unlike qcom_q6v5_pas.ko.
    check(len(fs) == IMAGES['vendor_dlkm'][0], 'unexpected ext4 length')
    def word(offset, fmt='I'):
        return u('<' + fmt, fs, offset)[0]

    check((word(1080, 'H'), word(1048), word(1064), word(1112, 'H'), word(1278, 'H')) ==
          (0xef53, 2, 256, 256, 0), 'unexpected ext4 geometry')

    def inode(number):
        group, index = divmod(number - 1, 256)
        at = word(4096 + 32 * group + 8) * 4096 + index * 256
        size = word(at + 4)
        magic, count, max_count, depth = u('<4H', fs, at + 40)
        check(magic == 0xf30a and 0 < count <= max_count <= 4 and size <= 8*1024*1024, "inode")
        if depth == 1:
            check(count == 1, "leaf count")
            logical,block,hi,_=u("<IIHH",fs,at+52)
            check(not logical and not hi and 0 < block < len(fs) // 4096,"leaf offset")
            at=block*4096-40
            magic,count,max_count,depth=u("<4H",fs,at+40)
        check(magic == 0xf30a and count <= max_count <= 340 and depth == 0, 'extent tree')
        data = bytearray()
        for j in range(count):
            logical, n, high, low = u('<IHHI', fs, at + 52 + 12 * j)
            check(logical*4096 <= size and logical*4096>=len(data), "gap")
            data.extend(bytes(logical*4096-len(data)))
            check(logical * 4096 == len(data) and not high and 0 < n < 32768
                  and (low + n) * 4096 <= len(fs), 'extent range')
            data.extend(fs[low * 4096:(low + n) * 4096])
        check(0 < size <= len(data), 'inode size')
        return data[:size]

    number = 2
    for key in (b'lib', b'modules', b'ipam.ko'):
        directory = inode(number)
        hits = []
        cursor = 0
        while cursor < len(directory):
            number, size, length = u('<IHB', directory, cursor)
            check(8 + length <= size <= 4096 - cursor % 4096 and cursor + size <= len(directory),
                  'directory length')
            if number and directory[cursor + 8:cursor + 8 + length] == key:
                hits.append(number)
            cursor += size
        check(len(hits) == 1, "missing or duplicate IPA entry")
        number,=hits
    return bytes(inode(number))


def select(table, clients):
    check(len(table) == 24*134*52, 'unexpected table layout')
    for i, name in NAMES.items():
        check(clients.get(i) == ('IPA_CLIENT_APPS_WAN_' + name).encode(), 'client mismatch')

    def record(row, index):
        return u('<13I', table, (row * 134 + index) * 52)

    matches = [row for row in range(24) if all(
        record(row, i)[0] == 1 and record(row, i)[5:12] == expected
        for i, expected in EXPECTED.items())]
    check(matches == [23], 'absent, ambiguous or shifted IPA_5_5 table')
    result = {}
    for i, name in NAMES.items():
        values = record(matches[0], i)
        check(values[0] == 1, 'invalid APPS WAN row')
        result[name] = dict(client=i, pipe=values[5], channel=values[6],
                            if_tlv=values[7], if_aos=values[8], ee=values[9],
                            prefetch=values[10], threshold=values[11])
    return result


def inspect(elf):
    check(len(elf) == 6349984 and sha256(elf).hexdigest() == PIN, 'wrong C11 ipam.ko')
    check(elf[:7] == b'\x7fELF\x02\x01\x01' and u('<HH', elf, 16) == (1, 183), 'ELF64 REL')
    start, = u('<Q', elf, 40)
    width, count, strings = u('<HHH', elf, 58)
    check(width == 64 and start + width * count <= len(elf), 'ELF sections')
    sections = [u('<IIQQQQIIQQ', elf, start + i * width) for i in range(count)]

    def section(i):
        off, n = sections[i][4:6]
        check(off + n <= len(elf), 'truncated section')
        return elf[off:off + n]

    def cstr(buf, off):
        return buf[off:buf.index(b'\0', off)]

    labels = section(strings)
    index = {cstr(labels, s[0]): i for i, s in enumerate(sections)}
    ro = index[b'.data']
    rel = index[b'.rela.data']
    sym = index[b'.symtab']
    check(sections[rel][6:8] == (sym, ro) and sections[rel][9] == sections[sym][9] == 24,
          'ELF relocation target')
    names = section(sections[sym][6])
    symbols = section(sym)
    rows = [u("<IBBHQQ", symbols, i) for i in range(0, len(symbols), 24)]
    named = {cstr(names, s[0]): s[3:] for s in rows if s[0]}
    base, offset, length = named[b'ipa_clients_strings']
    group, at, size = named[b'ipa3_ep_mapping']
    check(base == ro and group == index[b'.rodata'] and length == 134*8, 'table symbols')
    clients = {}
    relocations = section(rel)
    for j in range(0, len(relocations), 24):
        off, info, addend = u('<QQq', relocations, j)
        if not offset <= off < offset + length:
            continue
        i, rem = divmod(off-offset, 8)
        check(not rem and i not in clients and info & 0xffffffff == 257, 'ABS64 expected')
        symbol = rows[info >> 32]
        name = section(symbol[3])
        pos = symbol[4] + addend
        check(0 <= pos < len(name), 'invalid client string location')
        clients[i] = cstr(name, pos)
    return select(section(group)[at:at+size], clients)


def board(path):
    dtc = ROOT / 'work/dtc-1.8.1'
    env = dict(os.environ, DYLD_LIBRARY_PATH=str(dtc/'libfdt'))

    def get(fmt, node, prop):
        return subprocess.check_output([dtc/'fdtget', '-t', fmt, path, node, prop],
                                       text=True, env=env).strip()
    ipa = get('s', '/__symbols__', 'ipa_hw')
    props = {k: [int(x, 16) for x in get('x', ipa, k).split()] for k in
             ('qcom,ipa-hw-ver', 'qcom,ee', 'qcom,ipa-hw-mode', 'qcom,ipa-cfg-offset', 'reg')}
    check(props['qcom,ipa-hw-ver'] == [24] and props['qcom,ee'] == [0] and
          get('s', ipa, 'reg-names') == 'ipa-base gsi-base', 'IPA platform mismatch')
    return props


def main():
    hw = board(ROOT/'device/live.dtb')
    endpoints = inspect(module(read_partition(ROOT, 'vendor_dlkm')))
    print(json.dumps(dict(dt=hw, c11_ipam_sha256=PIN, family='IPA_5_5', row=23,
                          APPS_WAN=endpoints, wda_observed=False), indent=2))


if __name__ == '__main__':
    main()
