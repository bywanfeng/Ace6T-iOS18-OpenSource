#!/usr/bin/env python3
"""Audit C11 MCFG files and test the read-only RRQ policy entirely on the host."""
import argparse
from collections import Counter
from hashlib import sha256
import json
import os
from pathlib import Path
import re
from struct import unpack_from
import subprocess
import sys
import tempfile

from plr_c11_memory import IMAGES, check, read_partition

TOOLS = Path(__file__).resolve().parent
ROOT = TOOLS.parent
CONFIG = '/image/modem_pr/mcfg/configs/'
SW = CONFIG + 'mcfg_sw/'
HW = CONFIG + 'mcfg_hw/'
WIRE = '/readonly/firmware' + SW
HEADER = ROOT / 'port-full74/device/package/PlrMcfgReadOnly.hpp'
SW_MANIFEST = '8a6cc3c4bfda0c012a0ea834dee936c2c4262c2ba7960907216f68072e770076'


def allowed():
    source = HEADER.read_text()
    check(f'kRoot[] = "{WIRE}"' in source, 'wire prefix change')
    entries = re.findall(r'\{"([A-Za-z0-9/_.-]+)", (\d+),\s*"([0-9a-f]{64})"\}', source)
    files = {SW + path: (int(size), digest) for path, size, digest in entries}
    check(len(files) == len(entries) == 5, 'unexpected policy')
    return files


def mcfg_files(image):
    """Walk only the approved C11 FAT16 subtree. Reject ambiguous names and crossed chains."""
    size, digest = IMAGES['modem']
    check(size == len(image) and sha256(image).hexdigest() == digest, 'stock C11 modem only')
    check(unpack_from('<HBHBH', image, 11) == (4096, 4, 1, 2, 512)
          and unpack_from('<H', image, 22)[0] == 88 and image[54:62] == b'FAT16   ', 'C11 FAT geometry')
    root = (1 + 2 * 88) * 4096
    data = root + 512 * 32
    used = set()

    def chain(cluster, length=None):
        blob = bytearray()
        while cluster < 0xfff8:
            pos = data + (cluster - 2) * 16384
            check(cluster >= 2 and cluster not in used and pos + 16384 <= size, 'FAT16 chain')
            used.add(cluster)
            blob.extend(image[pos:pos + 16384])
            a, = unpack_from('<H', image, 4096 + 2 * cluster)
            b, = unpack_from('<H', image, 4096 + 88 * 4096 + 2 * cluster)
            check(a == b, 'FAT copies differ')
            cluster = a
        if length is not None:
            check(len(blob) - 16384 < length <= len(blob), 'FAT file size')
            del blob[length:]
        return blob

    def entries(blob):
        names = set()
        pieces = []
        serial = checksum = 0
        for pos in range(0, len(blob), 32):
            row = blob[pos:pos + 32]
            if not row[0]:
                break
            if row[0] == 0xe5 or row[0] == 46:
                check(not pieces, 'interrupted LFN')
                continue
            if row[11] == 15:
                if row[0] & 0x40:
                    check(not pieces, 'extra LFN start')
                    serial, checksum = row[0] & 0x3f, row[13]
                check(0 < serial < 21 and serial == row[0] & 0x3f and row[13] == checksum, 'LFN index')
                serial -= 1
                pieces.append(row[1:11] + row[14:26] + row[28:32])
                continue
            if row[11] & 8:
                check(not pieces, 'LFN on label')
                continue
            if pieces:
                crc = 0
                for value in row[:11]:
                    crc = (((crc & 1) << 7) + (crc >> 1) + value) & 255
                check(serial == 0 and crc == checksum, 'LFN checksum')
                name = b''.join(reversed(pieces)).decode('utf-16-le').split('\0', 1)[0]
                pieces.clear()
            else:
                stem, ext = row[:8].rstrip().decode(), row[8:11].rstrip().decode()
                name = (stem.lower() if row[12] & 8 else stem)
                if ext:
                    name += '.' + (ext.lower() if row[12] & 16 else ext)
            check(name and name.casefold() not in names and name not in ('.', '..') and
                  '/' not in name and '\\' not in name, 'FAT component')
            names.add(name.casefold())
            yield name, bool(row[11] & 16), *unpack_from('<HI', row, 26)
        check(not pieces, 'unfinished LFN')

    directory = image[root:data]
    for component in CONFIG.strip('/').split('/'):
        child, = [c for name, folder, c, _ in entries(directory) if folder and name == component]
        directory = chain(child)

    files = {}

    def visit(directory, path):
        check(path.count('/') < 20, 'too many levels')
        for name, folder, cluster, n in entries(directory):
            child = path + name
            if folder:
                sub = child + '/'
                if sub in (SW, HW) or sub.startswith((SW + 'generic/', HW + 'generic/')):
                    visit(chain(cluster), sub)
                continue
            target = ((path == SW and name in ('mbn_sw.txt', 'oem_sw.txt', 'oem_sw_lab.txt')) or
                      (path == HW and (name == 'mbn_hw.txt' or re.fullmatch(r'oem_hw_\d+\.txt', name))) or
                      (path.startswith(SW + 'generic/') and name == 'mcfg_sw.mbn') or
                      (path.startswith(HW + 'generic/') and name == 'mcfg_hw.mbn'))
            if target:
                check(child not in files and 0 < n <= 256 * 1024, 'invalid MCFG file')
                files[child] = chain(cluster, n)
    visit(directory, CONFIG)
    return files


def metadata(files, inventory):
    def paths(name):
        rows = [CONFIG + row.decode('ascii') for row in files[name].splitlines()]
        check(rows and len(set(rows)) == len(rows) and all(
            re.fullmatch(r'mcfg_[hs]w/generic/(?:[A-Za-z0-9_.-]+/)+mcfg_[hs]w\.mbn', row[len(CONFIG):])
            and not set(row.split('/')).intersection({'.', '..'}) for row in rows), 'invalid C11 manifest')
        return set(rows)

    def corpus(keys):
        raw = b''.join(f'{k} {len(files[k])} {sha256(files[k]).hexdigest()}\n'.encode() for k in sorted(keys))
        return dict(count=len(keys), bytes=sum(len(files[k]) for k in keys), sha256=sha256(raw).hexdigest())

    sw = {p for p in files if p.endswith('/mcfg_sw.mbn')}
    hw = {p for p in files if p.endswith('/mcfg_hw.mbn')}
    standard = paths(SW + 'mbn_sw.txt')
    oem = paths(SW + 'oem_sw.txt')
    lab = paths(SW + 'oem_sw_lab.txt')
    check(len(sw) == 433 and sw == standard and len(oem) == 413 and oem <= sw and
          len(lab) == 23 and lab <= sw and corpus(sw)['sha256'] == SW_MANIFEST, 'SW manifest')
    check(all(files[p][:4] == b'\x7fELF' for p in sw | hw), 'unexpected configuration format')
    requested_hw = paths(HW + 'mbn_hw.txt')
    hw_lists = [paths(p) for p in files if p.startswith(HW + 'oem_hw_')]
    unique = set().union(*hw_lists)
    check(len(hw) == len(requested_hw) == 105 and not requested_hw.intersection(files) and
          all(row.endswith('/mcfg_sw.mbn') for row in requested_hw), 'C11 HW index changed')
    check(corpus(hw)['sha256'] == 'c410fcdf4025afa366963150e03514b85c96f5b62a18b38593ddb8b86bfcacc8',
          'HW manifest')
    check(len(files) == 564 and len(hw_lists) == 22 and sum(map(len, hw_lists)) == 110 and len(unique) == 101
          and unique <= hw, 'C11 OEM hardware indices')
    candidates = {p for p in standard & oem if p.startswith(SW + 'generic/China/') and
                  '/Commercial/OPLUS_' in p and p not in lab}
    rules = allowed()
    check(set(rules) == candidates | {SW + 'mbn_sw.txt', SW + 'oem_sw.txt'}, 'policy versus C11')
    for p, (size, digest) in rules.items():
        check(len(files[p]) == size and sha256(files[p]).hexdigest() == digest, 'policy metadata')
    result = dict(software=corpus(sw), hardware=corpus(hw), oem_sw_matches=len(oem),
                  china=Counter(p.split('/')[8] for p in sw if p.startswith(SW + 'generic/China/')),
                  china_selected=len(candidates), hw_index_matches=0, oem_hw_indices=len(hw_lists),
                  oem_hw_rows=sum(map(len, hw_lists)), oem_hw_unique=len(unique),
                  hw_not_in_oem_indices=len(hw - unique), exact_allowlist=corpus(rules),
                  hardware_profile_selected=False, service_enabled=False)
    if inventory:
        result['inventory'] = [dict(name=p[len(CONFIG):], bytes=len(files[p]), sha256=sha256(files[p]).hexdigest(),
                                    in_policy=p in rules) for p in sorted(files)]
    return result


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--root', default=ROOT, type=Path)
    cli.add_argument('--ota', action='store_true', help='use local C11 firmware in memory only')
    cli.add_argument('--inventory', action='store_true', help='include public C11 path, size, hash and policy status')
    options = cli.parse_args()
    if options.inventory and not options.ota:
        cli.error('--inventory requires --ota')
    root = options.root.resolve()
    scratch = root / 'work/r58-scratch/storage/tmp'
    scratch.mkdir(exist_ok=True, parents=True)
    report = {'c11_checked': options.ota, 'hardware_status': 'unverified'}
    rules = allowed()
    with tempfile.TemporaryDirectory(dir=scratch, prefix='mcfg-') as folder:
        env = dict(os.environ, TMPDIR=folder)
        binary = Path(folder) / 'test-mcfg'
        args = ['clang++', '-std=c++17', '-O1', '-fno-rtti', '-fno-exceptions', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I', HEADER.parent,
                TOOLS / 'tests/r58/test-mcfg.cpp', '-o', binary]
        if sys.platform != 'darwin':
            args.append('-lcrypto')
        subprocess.run(args, check=True, cwd=folder, env=env)
        payload = b''
        if options.ota:
            files = mcfg_files(read_partition(root, 'modem'))
            report.update(metadata(files, options.inventory))
            entries = []
            for key in sorted(files):
                name = ('/readonly/firmware' + key).encode('ascii')
                entries.append(bytes((len(name), int(key in rules))) + name)
            payload = b''.join(files[key] for key in rules) + b''.join(entries)
        result = subprocess.run([binary] + (['--c11'] if options.ota else []), input=payload, env=env,
                                cwd=folder, check=True, stdout=subprocess.PIPE, timeout=30)
        report['tests'] = json.loads(result.stdout)
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
