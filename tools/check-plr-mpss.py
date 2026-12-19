#!/usr/bin/env python3
"""Cross-check stock DTs, C11 modem firmware and host-only transport models.

No device access. The only image accepted is the stock C11 OTA modem partition.
Run with work/venv/bin/python -B for the existing protobuf dependency.
"""
import argparse
import base64
import bz2
import hashlib
import json
import lzma
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
WORK = ROOT / 'work'
SCRATCH = WORK / 'r57-scratch/cellular'
DTC = WORK / 'dtc-1.8.1'
ACE = WORK / 'board/pinned/UniXNU-ace6t-ios27/board/package'
NUWA = WORK / 'ios18/nuwa/package'
COACHZ = WORK / 'community-research/sources/qcom-baseband-dd0199c/baseband'
OTA = ROOT / 'packages/PLR110_17.0.1.200_CN01_C11.zip'
MODEM_BYTES = 367001600
MODEM_HASH = 'cbb6c6ee8c51302f2bfaa50da73df1af06722d4198a3a71006c79959b8cf68b9'


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def digest(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def board(tree):
    def get(kind, *queries):
        args = [DTC / 'fdtget', '-t', kind, tree]
        for pair in queries:
            args.extend(pair)
        out = subprocess.check_output(args, text=True, env=dict(
            os.environ, DYLD_LIBRARY_PATH=str(DTC / 'libfdt'))).splitlines()
        require(len(out) == len(queries), 'incomplete fdtget response')
        return out if kind == 's' else [[int(x, 16) for x in row.split()] for row in out]

    names = ('modem_pas', 'modem_smp2p_in', 'modem_smp2p_out', 'ipcc_mproc', 'ipa_hw',
             'mdss_mdp', 'smem_mem', 'mpss_mem', 'q6_mpss_dtb_mem', 'system_cma',
             'dsm_partition_1_mem', 'dsm_partition_2_mem', 'ipa_gsi_mem')
    paths = dict(zip(names, get('s', *(('/__symbols__', key) for key in names))))
    mss, ipa = paths['modem_pas'], paths['ipa_hw']
    edge = mss + '/glink-edge'
    qrtr = edge + '/qcom,modem_qrtr'
    smp = paths['modem_smp2p_in'].rsplit('/', 1)[0]
    rmt = '/soc/qcom,rmtfs_sharedmem@0'
    desc = get('s', (mss, 'compatible'), (mss, 'status'), (mss, 'firmware-name'),
               (edge, 'transport'), (edge, 'qcom,glink-label'), (qrtr, 'qcom,glink-channels'),
               (paths['mdss_mdp'], 'compatible'), (paths['dsm_partition_2_mem'], 'status'),
               (mss, 'interrupt-names'), (rmt, 'compatible'), (ipa, 'firmware-names'))
    require(desc == ['qcom,alor-modem-pas', 'ok', 'modem.mdt modem_dtb.mdt', 'smem', 'mpss',
                     'IPCRTR', 'qcom,sde-kms', 'disabled', 'wdog fatal handover ready stop-ack shutdown-ack',
                     'qcom,sharedmem-uio', 'ipa_fws'], 'unexpected PLR110 board bindings')
    # Loader fixups can renumber phandles. Resolve each tree separately.
    ids = {name: v[0] for name, v in zip(names, get('x', *((paths[k], 'phandle') for k in names)))}
    regions = ('smem_mem', 'mpss_mem', 'q6_mpss_dtb_mem', 'dsm_partition_1_mem', 'ipa_gsi_mem')
    regs = get('x', *((paths[k], 'reg') for k in regions))
    require(all(len(v) == 4 and not v[0] and not v[2] and v[3] for v in regs), 'bad reserved range')
    ranges = {name: [v[1], v[3]] for name, v in zip(regions, regs)}
    (refs, irq, stop, signals, pid, mailbox, local, remote, smem, intents, smp_bell,
     ipa_ver, ipa_refs, ipa_reg, ipcc, rmt_reg, rmt_id) = get('x',
        (mss, 'memory-region'), (mss, 'interrupts-extended'), (mss, 'qcom,smem-states'),
        (edge, 'interrupts'), (edge, 'qcom,remote-pid'), (edge, 'mboxes'),
        (smp, 'qcom,local-pid'), (smp, 'qcom,remote-pid'), (smp, 'qcom,smem'),
        (qrtr, 'qcom,intents'), (smp, 'mboxes'), (ipa, 'qcom,ipa-hw-ver'), (ipa, 'memory-regions'),
        (ipa, 'reg'), (paths['ipcc_mproc'], 'reg'), (rmt, 'reg'), (rmt, 'qcom,client-id'))
    require(refs == [ids[k] for k in names[7:12]] and ipa_refs == [ids['ipa_gsi_mem']],
            'memory-region linkage mismatch')
    require(local == [0] and pid == remote == [1] and len(smem) == 2, 'MPSS host mismatch')
    require(len(irq) == 19 and irq[4::3] == [ids['modem_smp2p_in']] * 5 and
            stop == [ids['modem_smp2p_out'], 0], 'SMP2P interrupt routing mismatch')
    bits = dict(zip(desc[8].split()[1:], irq[5::3]))
    require(list(bits.values()) == [0, 2, 1, 3, 7], 'state bits changed')
    require(mailbox == [ids['ipcc_mproc'], 2, 0] and signals == [2, 0, 1] and
            smp_bell == [ids['ipcc_mproc'], 2, 2], 'IPCC route mismatch')
    require(intents == [0x800, 5, 0x2000, 3, 0x4400, 2], 'IPCRTR receive pools changed')
    require(rmt_reg == [0, 0, 0, 0x400000] and rmt_id == [1], 'RMTFS UIO contract changed')
    bus = (ACE / 'Ace6tSmemBus.h').read_text()
    require(ranges['smem_mem'] == [0x81d00000, 0x200000] and ipcc[1] == 0x1106000 and
            'memory.open(0x81d00000, kSmemSize)' in bus and 'ipcc.open(0x01106000, 0x1000)' in bus,
            'board bus differs from pinned wrapper')
    fifo = int(re.search(r'allocate\(kGlinkTx, (0x[0-9a-f]+)\)', bus)[1], 0)
    return dict(mpss=mss, display=paths['mdss_mdp'], ranges=ranges, mpss_phandle=refs[0],
                smem_local=local[0], smem_remote=remote[0], smp_items=smem, interrupt_bits=bits,
                glink_ipcc=mailbox[1:], smp_ipcc=smp_bell[1:], channel=desc[5], fifo=fifo,
                intents=list(zip(intents[::2], intents[1::2])), rmtfs_dynamic_bytes=rmt_reg[3],
                ipa_hw_ver=hex(ipa_ver[0]), ipa_base=hex(ipa_reg[1]), gsi_base=hex(ipa_reg[5]))


def stock_partition(dst):
    sys.path.insert(0, str(WORK))
    import update_metadata_pb2 as um
    with zipfile.ZipFile(OTA) as archive, OTA.open('rb') as source:
        info = archive.getinfo('payload.bin')
        require(info.compress_type == zipfile.ZIP_STORED, 'expected uncompressed payload entry')
        props = dict(line.split('=', 1) for line in
                     archive.read('payload_properties.txt').decode().splitlines() if '=' in line)
        source.seek(info.header_offset + 26)
        name_len, extra = struct.unpack('<HH', source.read(4))
        source.seek(name_len + extra, 1)
        start = source.tell()
        header = source.read(24)
        magic, version, n, sigsize = struct.unpack('>4sQQI', header)
        require(magic == b'CrAU' and version == 2 and n + 24 == int(props['METADATA_SIZE']) and
                n < 16 * 1024**2, 'unexpected OTA metadata')
        raw = source.read(n)
        require(hashlib.sha256(header + raw).digest() == base64.b64decode(props['METADATA_HASH']),
                'payload metadata digest mismatch')
        manifest = um.DeltaArchiveManifest.FromString(raw)
        part, = [p for p in manifest.partitions if p.partition_name == 'modem']
        require(part.new_partition_info.size == MODEM_BYTES and
                part.new_partition_info.hash.hex() == MODEM_HASH, 'unexpected C11 modem digest')
        base = source.tell() + sigsize
        bs = manifest.block_size
        require(bs == 4096, 'unexpected block size')
        with dst.open('xb') as out:
            for op in part.operations:
                require(base + op.data_offset + op.data_length <= start + info.file_size,
                        'out of payload range')
                source.seek(base + op.data_offset)
                data = source.read(op.data_length)
                if op.data_sha256_hash:
                    require(hashlib.sha256(data).digest() == op.data_sha256_hash, 'operation hash mismatch')
                expected = sum(e.num_blocks for e in op.dst_extents) * bs
                require(expected <= MODEM_BYTES, 'bad operation length')
                if op.type == um.InstallOperation.REPLACE_XZ:
                    data = lzma.decompress(data)
                elif op.type == um.InstallOperation.REPLACE_BZ:
                    data = bz2.decompress(data)
                elif op.type == um.InstallOperation.ZERO:
                    data = bytes(expected)
                elif op.type != um.InstallOperation.REPLACE:
                    raise ValueError('not a full OTA')
                require(len(data) == expected, 'operation length mismatch')
                off = 0
                for extent in op.dst_extents:
                    count = extent.num_blocks * bs
                    require(extent.start_block * bs == out.tell() and out.tell()+count <= MODEM_BYTES,
                            'noncontiguous extent')
                    out.write(data[off:off+count])
                    off += count
    require(dst.stat().st_size == MODEM_BYTES and digest(dst) == MODEM_HASH, 'incomplete modem partition')


def bridge_object(temp, record, kernel):
    """Recompile one isolated translation unit using the recorded XNU C++ recipe."""
    unit, = [r for r in record['records'] if Path(r['source']).name == 'PlrBattery.cpp']
    recipe = Path(unit['recipe'])
    require(recipe.parent.is_relative_to(kernel.parent) and digest(recipe) == unit['record_sha256'],
            'unexpected XNU recipe')
    args = unit['args'].copy()
    clang = subprocess.check_output(['xcrun', '--find', 'clang'], text=True).strip()
    require(Path(args[0]).resolve() == Path(clang).resolve() and
            args.count('-o') == args.count('-c') == args.count(unit['source']) == 1 and
            '--target=arm64e-apple-ios18.6.0' in args and
            not any(x.startswith(('-M', '@', '-load', '-plugin', '-fplugin', '-save-temps',
                                  '-serialize-diagnostics', '-dependency-file')) for x in args),
            'unexpected XNU compile flags')
    src = COACHZ / 'coachz_baseband.cpp'
    obj = temp / 'coachz_baseband.o'
    args[args.index(unit['source'])] = str(src)
    args[args.index('-o') + 1] = str(obj)
    args.extend(['-mgeneral-regs-only', '-I', COACHZ, '-I', COACHZ.parent / 'ipa'])
    subprocess.run(args, cwd=recipe.parent, env=dict(os.environ, TMPDIR=str(temp)),
                   check=True, timeout=90)

    def symbols(path, mode):
        return set(subprocess.check_output(['nm', mode, path], text=True).splitlines())

    needs = symbols(obj, '-uj')
    unresolved = needs - symbols(kernel, '-gj')
    return dict(source_sha256=digest(src), imported_names=len(needs),
                not_exported=sorted(unresolved), absent_even_locally=sorted(unresolved - symbols(kernel, '-j')))


def current_target(temp):
    native = json.loads((ROOT / 'port-full74/native.json').read_bytes())
    kernel = ROOT / native['native']
    require(digest(kernel) == native['sha256'], 'target kernel changed during build')
    folder = kernel.parents[3] / 'plr-touch'
    record = json.loads((folder / 'build.json').read_bytes())
    require(record['archive'] == native['archives']['PlrTouch']['sha256'] ==
            digest(folder / 'libPlrTouch.a'), 'mixed kernel and board archives')
    peers = {}
    for r in record['records']:
        src = Path(r['source'])
        if src.suffix not in ('.c', '.cpp'):
            continue
        require(digest(src) == r['sha256'], f'stale build record for {src.name}')
        text = src.read_text()
        for key in re.findall(r'\bbus\.open\((k\w+Host)\)', text):
            peers[key] = int(re.search(r'\b' + key + r'\s*=\s*(\d+)', text)[1])
    qrtr = folder / 'plr-peripherals'
    require(any(Path(r['source']) == qrtr / 'QcomQrtr.c' for r in record['records']),
            'target has no staged QcomQrtr.c')
    bridge = bridge_object(temp, record, kernel)
    require(digest(kernel) == native['sha256'], 'target changed during comparison')
    return qrtr, dict(native_sha256=native['sha256'], archive_sha256=record['archive'],
                      named_bus_open_calls=peers, qrtr_header_sha256=digest(qrtr / 'QcomQrtr.h'),
                      isolated_coachz_object=bridge)


def host(temp, facts, with_ota, qrtr=NUWA):
    params = dict(MODEM_BYTES=MODEM_BYTES, LOCAL_PID=facts['smem_local'], REMOTE_PID=facts['smem_remote'],
                  READY_BIT=facts['interrupt_bits']['ready'], FATAL_BIT=facts['interrupt_bits']['fatal'],
                  FIFO_SIZE=facts['fifo'], INTENT_MAX=max(s for s, count in facts['intents']))
    for label, key in [('MODEM', 'mpss_mem'), ('DTB', 'q6_mpss_dtb_mem'), ('IPA', 'ipa_gsi_mem')]:
        params[label + '_BASE'], params[label + '_SIZE'] = facts['ranges'][key]
    constants = (COACHZ / 'coachz_bb_esim.h').read_text()
    for label, macro in [('UIM_SERVICE', 'CBE_SVC_UIM'), ('UIM_STATUS', 'CBE_UIM_GET_CARD_STATUS')]:
        params[label] = int(re.search(r'#define ' + macro + r' (0x[0-9a-f]+)u', constants)[1], 0)
    require(params['UIM_SERVICE'] == 0xb and params['UIM_STATUS'] == 0x2f, 'unexpected UIM constants')
    params['QRTR_LIMIT'] = int(re.search(r'#define MAX_PACKET (\d+)u', (qrtr / 'QcomQrtr.c').read_text())[1])
    (temp / 'board.h').write_text(''.join(f'#define {k} {v}u\n' for k, v in params.items()))
    adsp = ACE / 'Adsp'
    src = Path(__file__).with_name('plr-mpss-host.c').resolve()
    env = dict(os.environ, TMPDIR=str(temp))
    cc = ['clang', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror']
    rename = ['parse', 'place', 'metadata_size', 'metadata', 'span']
    subprocess.run([*cc, *(f'-Dqcom_mdt_{s}=ace_qcom_mdt_{s}' for s in rename),
                    '-c', adsp / 'QcomMdt.c', '-o', temp / 'ace.o'], check=True, cwd=temp, env=env)
    binary = temp / 'host'
    subprocess.run([*cc, '-I', temp, '-I', ACE, '-I', qrtr, '-I', NUWA, '-I', COACHZ, src,
                    NUWA / 'FatVolume.c', NUWA / 'QcomMdt.c', qrtr / 'QcomQrtr.c',
                    adsp / 'QcomSmp2p.c', adsp / 'QcomGlink.c', temp / 'ace.o', '-o', binary],
                   check=True, cwd=temp, env=env)
    args = [binary]
    if with_ota:
        img = temp / 'stock-c11.img'
        stock_partition(img)
        args.append(img)
    return json.loads(subprocess.check_output(args, cwd=temp, env=env, timeout=30))


def inspect(with_ota, with_target):
    live = ROOT / 'device/live.dtb'
    selected = WORK / 'trees/selected.dtb'
    previous = json.loads((ROOT / 'reports/boardcheck.json').read_bytes())
    require(digest(selected) == previous['selected_sha256'], 'unverified reconstructed DT')
    a, b = board(live), board(selected)
    handles = [hex(facts.pop('mpss_phandle')) for facts in (a, b)]
    require(a == b, 'stock vs live MPSS binding mismatch')
    SCRATCH.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=SCRATCH, prefix='mpss-') as d:
        results = host(Path(d), a, with_ota)
        if with_target:
            qrtr, target = current_target(Path(d))
            target.update(host(Path(d), a, False, qrtr))
            results['local_build'] = target
    return dict(board=a, stock_selection=previous['selected'], live_and_stock_phandles=handles,
                dt_sha256=[digest(live), digest(selected)], stock_modem_sha256=MODEM_HASH if with_ota else None,
                **results, hardware_status='unverified')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--skip-ota', action='store_true', help='DT and memory-only models, no firmware test')
    cli.add_argument('--current-target', action='store_true', help='also compare current compiled PLR110 sources')
    opts = cli.parse_args()
    print(json.dumps(inspect(not opts.skip_ota, opts.current_target), indent=2))
