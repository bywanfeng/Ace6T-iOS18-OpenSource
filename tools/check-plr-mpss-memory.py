#!/usr/bin/env python3
"""Offline PLR110 memory audit. All private inputs are opt-in, never sent or retained."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import runpy
import struct
import subprocess
import tempfile

from plr_c11_memory import BUNDLE_BYTES, REGIONS, c11_audit, check

ROOT = Path(__file__).resolve().parents[1]
FW = Path('work/full74/fw')
DT_HASH = '746a349d2b223e4767e90b22c7bc2462e8f6a33a861643b400e0d983215b8b61'
SOURCE_HASHES = {
    'alor.dtsi': '2f3e8662c8e84eb7e6d4b1cc00303b19051a2434a688b2a07458b9157e3b4999',
    'alor-reserved-memory.dtsi': '45c5bed7e1a9320473fa8c14d475f774dd3ce830235ade9436ab5cc59a24b1cb',
    'qcom_q6v5_pas.c': '4bed2c9e1180b899f22eebcd622ee76f0cab2bfdd8656f1672b158a88136f3fd',
    'mdt_loader.c': '771f5d9cfc1a266ef0326be4f891ede86572bfbe11bca3260a3eaaa71472d09a',
}
DISABLED = 'dsm_partition_2_mem'
LINKS = ('mpss_mem', 'q6_mpss_dtb_mem', 'system_cma', 'dsm_partition_1_mem', DISABLED)
ORDER = ('dtb_init', 'dtb_load', 'prepare', 'assign', 'power', 'dtb_auth', 'modem_init',
         'modem_load', 'modem_auth', 'wait_ready')


def checked_assignment(index, count, disabled):
    check(index == 3 and 0 < count <= len(LINKS) - index, 'invalid assignment interval')
    targets = LINKS[index:index + count]
    check(not disabled.intersection(targets), 'disabled DSM assignment')
    return targets


def check_dma32(address, size, exclusions=()):
    # Necessary range constraints only. No ownership or coherency is inferred.
    check(0 < address < 2 ** 32 and 0 < size <= 2 ** 32 - address, 'outside DMA32')
    for start, length in ((0x84a00000, 0x5f80000), (0x8aa00000, 0x1a400000), *exclusions):
        check(address + size <= start or start + length <= address, 'DMA buffer overlaps reservation')


def verify_order(events):
    check(tuple(events) == ORDER, 'unexpected PAS order')


def sources(folder):
    for prefix in ('ace_6t-', 'oneplus_15r-'):
        for filename, digest in SOURCE_HASHES.items():
            check(sha256((folder / (prefix + filename)).read_bytes()).hexdigest() == digest,
                  'OnePlusOSS source drift')
    pas = (folder / 'ace_6t-qcom_q6v5_pas.c').read_text()
    params = pas.split('struct adsp_data alor_mpss_resource = {')[1].split('};')[0]
    def integer(field):
        return int(re.search(r'\.' + field + r' = (0x[0-9a-f]+|\d+),', params)[1], 0)

    check((integer('region_assign_idx'), integer('region_assign_count'), integer('pas_id'),
           integer('dtb_pas_id')) == (3, 2, 4, 38) and '.dma_phys_below_32b = true' in params,
          'public descriptor')
    pats = ('qcom_mdt_pas_init(adsp->dev, adsp->dtb_firmware',
            'qcom_mdt_load_no_init(adsp->dev, adsp->dtb_firmware',
            'qcom_q6v5_prepare(&adsp->q6v5)', 'adsp_assign_memory_region(adsp)',
            'adsp_pds_enable(adsp, adsp->proxy_pds', 'qcom_scm_pas_auth_and_reset(adsp->dtb_pas_id)',
            'qcom_mdt_pas_init(adsp->dev, adsp->firmware', 'qcom_mdt_load_no_init(adsp->dev, adsp->firmware',
            'qcom_scm_pas_auth_and_reset(adsp->pas_id)', 'qcom_q6v5_wait_for_start(')
    load = pas[pas.index('static int adsp_load('):pas.index('static int adsp_stop(')]
    events = [event for _, event in sorted((load.index(pat), key) for key, pat in zip(ORDER, pats))]
    verify_order(events)
    check('DMA_BIT_MASK(32)' in pas and 'of_reserved_mem_device_init_by_idx(adsp->dev, adsp->dev->of_node, 2)'
          in pas, 'DMA32 CMA index')
    return dict(branches_identical_for=SOURCE_HASHES, public_assignment=LINKS[3:5],
                public_matches_selected=False, public_load_order=events)


def board(root, temp):
    dtc = root / 'work/dtc-1.8.1'
    env = dict(os.environ, DYLD_LIBRARY_PATH=str(dtc / 'libfdt'),
               LD_LIBRARY_PATH=str(dtc / 'libfdt'), TMPDIR=str(temp))
    trees = root / 'work/trees'
    base = trees / 'base-4.dtb'
    overlay = trees / 'overlay-0.dtbo'
    merged = temp / 'checked.dtb'
    subprocess.run([dtc / 'fdtoverlay', '-i', base, '-o', merged, overlay], check=True, env=env)
    check(sha256(merged.read_bytes()).hexdigest() == DT_HASH and
          merged.read_bytes() == (trees / 'selected.dtb').read_bytes(), 'C11 overlay selection')
    handles = []
    for tree in (base, merged, root / 'device/live.dtb'):
        def get(node, prop, string=False):
            args = [dtc / 'fdtget', '-t', 's' if string else 'x', '-d', 'absent', tree, node, prop]
            value = subprocess.check_output(args, text=True, env=env).strip()
            if string or value == 'absent':
                return value
            return [int(x, 16) for x in value.split()]

        nodes = {key: get('/__symbols__', key, True) for key in (*REGIONS, 'system_cma', 'modem_pas')}
        mss = nodes['modem_pas']
        refs = get(mss, 'memory-region')
        check(get(mss, 'compatible', True) == 'qcom,alor-modem-pas' and get(mss, 'status', True) == 'ok'
              and refs == [get(nodes[key], 'phandle')[0] for key in LINKS]
              and len(set(refs)) == len(LINKS), 'modem phandle order')
        handles.append([hex(n) for n in refs])
        for key, (addr, n) in REGIONS.items():
            if tree == base and key == 'mpss_mem':
                n = 0xeb00000
            status = 'disabled' if tree != base and key == DISABLED else 'absent'
            path = nodes[key]
            check(get(path, 'reg') == [0, addr, 0, n] and get(path, 'no-map') == []
                  and get(path, 'status', True) == status, 'stock region ' + key)
        cma = nodes['system_cma']
        check(get(cma, 'reg') == 'absent' and get(cma, 'reusable') == [] and
              get(cma, 'alloc-ranges') == [0, 0, 0, 0xffffffff] and
              get(cma, 'alignment') == [0, 0x400000] and get(cma, 'size') == [0, 0x2400000],
              '32-bit dynamic CMA')
    iomem = (root / 'device/iomem.txt').read_text()
    ram = [(int(a, 16), int(b, 16) + 1) for a, b in
           re.findall(r'^([0-9a-f]+)-([0-9a-f]+) : System RAM$', iomem, re.M)]
    for key, (addr, n) in REGIONS.items():
        check(any(a < addr + n and addr < b for a, b in ram) == (key == DISABLED), 'RAM conflict ' + key)
    check((0x89b00000, 0x8aa00000) in ram and (0x98200000, 0x99500000) in ram, 'C11 freed RAM ranges')
    mmap = root / 'work/full74/uefi/mu/Platforms/OnePlus/macanPkg/Library/MemoryMapLib/MemoryMapLib.c'
    source = mmap.read_text()
    for key, addr, n in [('DSM', 0x84a00000, 0x5f80000), ('PIL_Reserved', 0x8aa00000, 0x1a400000)]:
        line, = [s for s in source.splitlines() if '"' + key + '"' in s]
        check([int(x, 16) for x in re.findall('0x[0-9A-Fa-f]+', line)] == [addr, n] and
              'Reserv,' in line, 'Mu reservation ' + key)
    return dict(base_overlay=[4, 0], selected_sha256=DT_HASH, links=LINKS, base_selected_live=handles,
                android_ram_in_disabled_dsm2=True, mu_reserved_both=True, dynamic_cma_bytes=0x2400000,
                ranges={key: [hex(a), hex(a + n)] for key, (a, n) in REGIONS.items()})


def wire_plan(fw):
    raw = (fw / 'PlrSpecs.inc').read_text()
    rows = [(int(n), h.replace('0x', '').replace(',', '')) for n, h in
            re.findall(r'^\{(\d+)u,\d+u,\{([0-9a-fx,]+)\}\}', raw, re.M)]
    check(len(rows) == 38 and sum(n for n, _ in rows) == 8659980407, 'v1 volume plan')
    for slot, (n, digest) in enumerate(rows):
        for off in range(0, n, 1 << 20):
            yield slot, off, min(n - off, 1 << 20), n, digest


def archive_adt(data):
    nodes = {}

    def walk(cursor, parent, depth):
        count, children = struct.unpack_from('<II', data, cursor)
        check(0 < count < 4096 and children < 4096 and depth < 64, 'ADT node')
        cursor += 8
        props = {}
        for _ in range(count):
            key, size = struct.unpack_from('<32sI', data, cursor)
            key = key.rstrip(bytes(1)).decode()
            size &= 0xffffff
            cursor += 36
            check(key not in props and cursor + size <= len(data), 'ADT key')
            props[key] = data[cursor:cursor + size]
            cursor += (size + 3) & ~3
        path = parent + '/' + props['name'].rstrip(bytes(1)).decode()
        check(path not in nodes, 'ADT path')
        nodes[path] = props
        for _ in range(children):
            cursor = walk(cursor, path, depth + 1)
        return cursor

    check(walk(0, '', 0) == len(data), 'ADT trailer')
    chosen = nodes['/device-tree/chosen']
    check([int.from_bytes(chosen[k], 'little') for k in ('dram-base', 'dram-size', 'darwinboot-memory-size')]
          == [0x8c0000000, 5 << 30, 4 << 30], 'ADT banks')
    check('darwinboot-memory-outside' not in chosen and 'darwinboot-memory-excluded' not in chosen and
          chosen['plr-volume-reservations'] == bytes(4096) and
          nodes['/device-tree/defaults']['pmap-io-ranges'] == bytes(40 * 24), 'ADT handoff')
    return dict(bank_bytes=5 << 30, managed_bytes=4 << 30, pre_handoff_slots=40,
                audio_heap_placeholder='AudioPdHeap' in nodes['/device-tree/chosen/memory-map'])


def recorded_run(root, token):
    check(bool(re.fullmatch('[0-9a-f]{16}', token)), 'archive ID')
    folder = root / 'work/full74/out' / token
    boot = json.loads((folder / 'boot.json').read_bytes())
    check(boot['nonce'] == token and boot['machine'] == 'PLR110' and boot['build'] == '22G100',
          'archive identity')
    submitted = json.loads((folder / 'submitted.json').read_bytes())
    result = json.loads((folder / 'boot-result.json').read_bytes())
    rx = json.loads((folder / 'xnu-usb.json').read_bytes())
    check(submitted['requested_nonce'] == result['boot_id'] == rx['boot_id'] == token and
          submitted['image'] == result['image'] == boot['image_sha256'] and result['simulation'] is False
          and submitted['kernel'] == boot['kernel'] and rx['bytes'] == (folder / 'xnu.log').stat().st_size,
          'archive evidence mismatch')
    api = runpy.run_path(str(root / 'tools/check-plr-cellular.py'))
    adt = archive_adt(api['read_payload'](folder, boot)['kernel.macho.adt'])
    firmware = (folder / 'firmware.log').read_bytes()
    check(b'Memory Allocation 0x00000000 0x84A00000 - 0x8A97FFFF' in firmware, 'missing EFI DSM log')
    check(b'PLR volume lease result 0' in (folder / 'xnu.log').read_bytes(), 'missing XNU lease')
    plan = wire_plan(root / FW)
    stages = {}
    state, total, blocks, begin, last = 'request', 0, 0, None, None
    matched = False
    with (folder / 'usb-transfer.jsonl').open() as stream:
        for line in stream:
            event = json.loads(line)
            name = event['event']
            if name == 'wait_receiver':
                check(not matched and event['nonce'] == token, 'mixed run')
                matched = True
            elif name == 'stage':
                check(not blocks and event['id'] not in stages and event['status'] == 0, 'firmware stage')
                stages[event['id']] = event['args']
            elif name == 'request':
                check(matched and state == name and 5 in stages, 'USB request order')
                expected = next(plan, None)
                check(tuple(event[k] for k in ('slot', 'offset', 'size', 'total', 'sha256')) == expected,
                      'USB request plan')
                if begin is None:
                    begin = event['elapsed_ns']
                blocks += 1
                total += event['size']
                state = 'tx_return'
            elif name == 'tx_return':
                check(state == name and event['size'] == expected[2] and event['block'] == blocks,
                      'short USB return')
                state = 'device_rx'
            elif name == 'device_rx':
                check(state == name and event['blocks'] == blocks and event['bytes'] == total, 'partial RX')
                last = event['elapsed_ns']
                state = 'request'
            elif name == 'end_receipt':
                check(state == 'request' and next(plan, None) is None and bytes.fromhex(event['raw']) ==
                      struct.pack('<8sIIQQ32s', b'PLR18END', 38, blocks, total, 0, bytes(32)), 'receipt')
                state = 'done'
            elif name == 'fault':
                raise ValueError('archived transfer fault')
    check(begin is not None and last > begin and state == 'done' and blocks == 8262 and total == boot['volume_bytes'] == 8659980407
          and stages[5][:2] == [(1 << 40) - 1] * 2 and stages[1][0] == 0x320000000, 'incomplete v1 lease')
    base, n = stages[0x41][:2]
    check(n == 1 << 32 and 0x8c0000000 <= base <= 0xa00000000 - n, 'XNU window')
    duration = (last - begin) / 1e9
    return dict(adt=adt, xnu=[hex(base), hex(base + n)], blocks=blocks, wire_bytes=total, dsm_reserved=True,
                observed_seconds=round(duration, 3), additional_seconds_estimate=round(duration * BUNDLE_BYTES / total, 3))


def pool(root, temp, base):
    fw = root / FW
    host = Path(__file__).with_name('plr-mpss-memory-host.c').resolve()
    env = dict(os.environ, TMPDIR=str(temp))
    binary = temp / 'pool'
    subprocess.run(['clang', '-std=c11', '-Wall', '-Wextra', '-Werror', '-O1', '-I', fw,
                    host, fw / 'PlrReserve.c', '-o', binary], check=True, cwd=temp, env=env)
    return json.loads(subprocess.check_output([binary, str(base), str(BUNDLE_BYTES)], env=env, cwd=temp))


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--root', type=Path, default=ROOT)
    cli.add_argument('--board', action='store_true', help='check local DTBs, Android iomem and Mu source')
    cli.add_argument('--ota', action='store_true', help='verify the local C11 modem and vendor_dlkm')
    cli.add_argument('--sources', type=Path, help='directory with eight public source files')
    cli.add_argument('--run', help='correlate a private archived PLR110 boot by its 16-digit token')
    cli.add_argument('--staged', help='inspect ADT and addon of a staged package by its 16-digit token')
    args = cli.parse_args()
    root = args.root.resolve()
    scratch = root / 'work/r58-scratch/board/tmp'
    scratch.mkdir(parents=True, exist_ok=True)
    report = dict(hardware_status='unverified', authentication_executed=False, firmware_output=False)
    with tempfile.TemporaryDirectory(dir=scratch, prefix='audit-') as folder:
        temp = Path(folder)
        if args.sources:
            report['source'] = sources(args.sources)
        if args.board:
            report['board'] = board(root, temp)
        if args.ota:
            report['c11'] = c11_audit(root)
            if args.board:
                vendor = report['c11']['vendor']
                report['c11']['selected_assignment'] = checked_assignment(
                    vendor['assign_index'], vendor['assign_count'], {DISABLED})
        if args.staged:
            check(bool(re.fullmatch('[0-9a-f]{16}', args.staged)), 'staged ID')
            stage = root / 'work/full74/out' / args.staged
            boot = json.loads((stage / 'boot.json').read_bytes())
            check(boot['nonce'] == args.staged and boot['machine'] == 'PLR110' and boot['build'] == '22G100',
                  'staged package identity')
            api = runpy.run_path(str(root / 'tools/check-plr-cellular.py'))
            payload = api['read_payload'](stage, boot)
            addon = len(payload['kernel.macho.gpuaddon'])
            maker = (root / 'port-full74/device/scripts/make-plr-addon.py').read_text()
            cap = int(re.search(r'^MAX_ADDON_BYTES = ([0-9_]+)', maker, re.M)[1])
            report['staged'] = dict(adt=archive_adt(payload['kernel.macho.adt']), addon_bytes=addon,
                                    source_addon_limit=cap, room_under_limit=cap - addon,
                                    raw_bundle_fits=addon + BUNDLE_BYTES <= cap)
        base = 0x8c0004000
        if args.run:
            report['historical'] = recorded_run(root, args.run)
            base = int(report['historical']['xnu'][0], 16)
        report['pool'] = pool(root, temp, base)
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
