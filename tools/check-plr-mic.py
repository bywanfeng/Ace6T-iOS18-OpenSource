#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Audit PLR110 recording prerequisites offline. No device access or audio samples.

The current tree, optional archived boot and optional exported ACDB route are
reported separately. Success means the inputs were checked, never that a
recording was made. --require-input rejects a playback-only source tree.
"""
import argparse
import json
from pathlib import Path
import plistlib
import re
import runpy
import struct
import subprocess as sp
import sys
import tempfile
import xml.etree.ElementTree as ET

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ROOT / 'port-full74/device/scripts'
BOARD = ROOT / 'work/board/pinned/UniXNU-ace6t-ios27/board'
SCRATCH = ROOT / 'work/r57-scratch'
STAGE = ROOT / 'work/full74/addon-stage'
ACDB = runpy.run_path(str(SCRIPTS / 'plr_acdb.py'))
GRAPH = 'd1e95d882f2ab8eecd7df607cbf5539c10e0b0364c060f659abf7e692f0353f8'
CAL = 'a8dbd5de81999ff9db299b60939943454c504f166782f70ef54878329e9d7251'
EXPORTER = 'bade5e9675454151fad460dc05eaffde2bf74df0e4f7d8549a536ace35c47e5b'


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


def one(items, field):
    check(len(items) == 1, f'expected one {field}, got {len(items)}')
    return items[0]


def board_route(etc):
    # Resolve the default low-latency TX use case. Do not select a call or
    # speaker-protection feedback path just because the device is named TX.
    resource = ET.parse(etc / 'resourcemanager.xml')
    device = one([d for d in resource.iter('in-device')
                  if d.findtext('id') == 'PAL_DEVICE_IN_HANDSET_MIC'], 'handset mic')
    mixer = ET.parse(etc / 'mixer_paths.xml')
    path = one([d for d in mixer.getroot().findall('path')
                if d.get('name') == device.findtext('snd_device_name')], 'handset mixer')
    controls = {c.get('name'): c.get('value') for c in path.findall('ctl')}
    names = ('ADC1 MUX', 'ADC3 MUX', 'ADC1 ChMap', 'ADC3 ChMap', 'TX SMIC MUX0', 'TX SMIC MUX1')
    check(all(controls.get(k) == '1' for k in ('TX_AIF1_CAP Mixer DEC0', 'TX_AIF1_CAP Mixer DEC1',
          'AMIC1_MIXER Switch', 'AMIC4_MIXER Switch')), 'missing TX/AMIC mixer controls')
    kv = ET.parse(etc / 'usecaseKvManager.xml')
    pairs = []
    for kind, attr, label, selection in (
        ('device', 'id', 'PAL_DEVICE_IN_HANDSET_MIC', {}),
        ('stream', 'type', 'PAL_STREAM_LOW_LATENCY', {'Direction': 'TX', 'Instance': '1'}),
        ('stream', 'type', 'PAL_STREAM_RAW', {'Direction': 'TX'}),
    ):
        route = one([r for r in kv.iter(kind) if r.get(attr) == label], label)
        group = one([r for r in route if r.attrib == selection], f'{label} controls')
        entry = one(group.findall('graph_kv'), 'ACDB key')
        pairs.append(tuple(int(entry.get(k), 0) for k in ('key', 'value')))
    check(pairs[1] == pairs[2] and pairs[:2] == [(0xa3000000, 0xa3000004), (0xb1000000, 0xb1000009)],
          'unexpected handset/TX use case')
    policy = ET.parse(etc / 'audio/audio_module_config_primary.xml')
    port = one([p for p in policy.iter('devicePort') if p.get('tagName') == 'built_in_mic'], 'built-in mic')
    check(port.get('deviceType') == 'IN_MICROPHONE' and port.get('defaultDevice') == 'true',
          'unexpected primary input')
    dts = (ROOT / 'device/live.dts').read_text()
    check('qcom,model = "alor-mtp-wcd9378-snd-card"' in dts and
          re.search(r'wcd9378-tx-slave\s*\{[^}]*status = "ok"', dts), 'unexpected TX codec')
    return {
        'codec': 'WCD9378', 'backend': device.findtext('back_end_name'),
        'default_pcm': [int(device.findtext(key)) for key in ('samplerate', 'bit_width', 'channels')],
        'default_input': port.get('address'), 'mixer': {k: controls[k] for k in names},
        'keys': [[f'{k:08x}', f'{v:08x}'] for k, v in pairs[:2]],
    }


def current_tree():
    hal = (BOARD / 'hal/Ace6tAudioPlugIn.c').read_text()
    abi = (BOARD / 'package/Ace6tAudioAbi.h').read_text()
    service = (BOARD / 'package/Ace6tAudioService.cpp').read_text()
    worker = (BOARD / 'package/Ace6tAdsp.cpp').read_text()
    vad = STAGE / 'audio-tunings/AID0/VAD/graph_configurations.plist'
    routes = plistlib.loads(vad.read_bytes())['Configurations'] if vad.exists() else {}
    return {
        'pinned_source_markers': {
            'hal_write_mix': 'kAudioServerPlugInIOOperationWriteMix' in hal,
            'hal_read_input': 'kAudioServerPlugInIOOperationReadInput' in hal,
            'input_map': 'Ace6tAudioInputMemory' in abi and 'Ace6tAudioInputMemory' in service,
            'input_start_stop': all('Ace6tAudio' + op + 'Input' in abi for op in ('Start', 'Stop')),
            'dsp_read_done': bool(re.search(r'0x05001005|AR_OP_READ_DONE', worker, re.I)),
        },
        'stage_aid0_routes': len(routes),
        'stage_aid0_mic_routes': sorted(k for k in routes if 'mic' in k.lower()),
    }


def archived(boot_id):
    # The archive helper verifies boot, FAT and payload hashes before use.
    check(re.fullmatch('[0-9a-f]{16}', boot_id), 'provide one 16-character boot ID')
    folder = ROOT / 'work/full74/out' / boot_id
    boot = json.loads((folder / 'boot.json').read_text())
    check((boot['nonce'], boot['machine'], boot['build']) == (boot_id, 'PLR110', '22G100'),
          'wrong boot archive')
    reader = runpy.run_path(str(ROOT / 'tools/check-plr-cellular.py'))
    files = reader['addon'](reader['read_payload'](folder, boot)['kernel.macho.gpuaddon'])
    names = files.get('etc/logdump/processes.txt', b'').decode().splitlines()
    result = {
        'boot': boot_id, 'audio_files': sum(p.startswith('audio/') for p in files),
        'adsp_files': sum(p.startswith('fw/adsp/') for p in files),
        'logged_names': [n for n in ('VoiceMemos', 'voicememod', 'audiomxd') if n in names],
    }
    for log in ('xnu.log', 'live.log'):
        if not (folder / log).exists():
            continue
        lines = (folder / log).read_bytes().split(b'\n')
        counts = result[log] = {}
        for key, query in (
            ('voice_memo_mentions', rb'\bVoice[ ._-]?Memo[sD]?\b'),
            ('audiomxd_timeout', rb'ERROR: checkin with service: audiomxd\b'),
            ('audiomxd_alive', rb'watchdog poll for service audiomxd returned successfully'),
            ('audiomxd_exit', rb'PLR exit request [0-9]+ audiomxd\b'),
        ):
            expr = re.compile(query, re.I)
            hits = [i for i, line in enumerate(lines, 1) if expr.search(line)]
            counts[key] = {'count': len(hits)}
            if hits:
                counts[key].update(first=hits[0], last=hits[-1])
    return result


# Use the original checked ACDB exporter for parsing, length checks and output.
# The only replacement is a two-key TX entry point, never an amplifier route.
TX_MAIN = r'''
int main(void) {
    AcdbDataFiles files = {.num_files = 1};
    static const char path[] = "./acdb_cal.acdb";
    memcpy(files.acdbFiles[0].fileName, path, sizeof(path));
    files.acdbFiles[0].fileNameLen = sizeof(path);
    int status = acdb_init(&files, NULL);
    if (status) { fprintf(stderr, "ACDB init failed %d\n", status); return 1; }
    AcdbKeyValuePair keys[] = {{0xa3000000,0xa3000004}, {0xb1000000,0xb1000009}};
    AcdbGraphKeyVector route = {2, keys};
    AcdbGetGraphRsp graph = {0};
    uint32_t ids[2] = {0};
    int rc = readGraph(&route, &graph);
    if (!rc) rc = writePayload(route, &graph, ids, 2, "mic-graph.bin");
    const AcdbGraphKeyVector empty = {0, NULL};
    if (!rc) rc = writeCalibration(ids, 2, empty, empty, "mic-cal.bin");
    if (rc) fprintf(stderr, "TX export failed %d (subgraphs %u)\n", rc, graph.num_subgraphs);
    free(graph.subgraphs);
    acdb_deinit();
    return rc ? 1 : 0;
}
'''


def params(blob):
    offset = 0
    while offset < len(blob):
        check(len(blob) - offset >= 16, 'short APM header')
        iid, kind, size, status = struct.unpack_from('<4I', blob, offset)
        end = offset + 16 + size
        check(not status and size > 0 and end <= len(blob), 'bad APM parameter')
        yield iid, kind, blob[offset + 16:end]
        offset = (end + 7) & ~7
    check(offset == len(blob), 'bad APM alignment')


def inspect_graph(graph, calibration):
    modules, edges = {}, {}
    for iid, kind, body in params(graph):
        check(iid == 1, 'expected APM')
        if kind not in (0x08001002, 0x08001004):
            continue
        data = list(x[0] for x in struct.iter_unpack('<I', body))
        pos = 1
        for _ in range(data[0]):
            if kind == 0x08001002:
                subgraph, container, count = data[pos:pos+3]
                pos += 3
                for _ in range(count):
                    module, instance = data[pos:pos+2]
                    check(instance not in modules, 'duplicate module')
                    modules[instance] = (module, subgraph, container)
                    pos += 2
            else:
                src, _, dst, _ = data[pos:pos+4]
                edges.setdefault(src, []).append(dst)
                pos += 4
        check(pos == len(data), 'module or edge list length')
    dma = one([i for i, (m, _, _) in modules.items() if m == 0x07001024], 'codec DMA')
    sink = one([i for i, (m, _, _) in modules.items() if m == 0x07001001], 'read endpoint')
    queue = [[dma]]
    while queue:
        route = queue.pop(0)
        if route[-1] == sink:
            break
        queue.extend(route + [i] for i in edges.get(route[-1], ()) if i not in route and i in modules)
    else:
        raise ValueError('no path from codec DMA to shared input')
    config = {(i, p): b for i, p, b in params(calibration)}
    hz, bits, channels, _ = struct.unpack('<IHHI', config[dma, 0x08001017])
    return {
        'graph_bytes': len(graph), 'calibration_bytes': len(calibration),
        'subgraphs': sorted({f'{sg:08x}' for _, sg, _ in modules.values()}),
        'dma_to_read_endpoint': [f'{i:04x}' for i in route],
        'initial_pcm': [hz, bits, channels],
        'dma_interface_in_calibration': (dma, 0x08001063) in config,
        'outside_graph_destinations': sorted({f'{i:04x}' for chain in edges.values() for i in chain if i not in modules}),
    }


def export_route(etc, gs, dest):
    def git(*cmd):
        return sp.check_output(['git', '-C', gs, *cmd], text=True).strip()
    check(git('rev-parse', 'HEAD') == ACDB['REV'] and
          not git('status', '--porcelain', '--', 'acdb', 'ar_osal'), 'unexpected AudioReach source')
    source = ACDB['check_file'](BOARD / 'scripts/export-ace6t-speaker-graph.c', EXPORTER)
    cal = ACDB['check_file'](etc / 'acdbdata/acdb_cal.acdb', ACDB['ACDB'])
    osal = gs / 'ar_osal/src/linux'
    dest.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(dir=dest) as scratch:
        tmp = Path(scratch).resolve()
        (tmp / 'mic.c').write_text(source.read_text().split('int main(')[0] + TX_MAIN)
        (tmp / 'acdb_cal.acdb').write_bytes(cal.read_bytes())
        sp.run(['xcrun', 'clang', '-DAR_OSAL_USE_SYSLOG', '-std=gnu11', '-O2',
                '-Wno-incompatible-pointer-types', '-Wno-format', '-Wno-address-of-packed-member',
                '-I', gs / 'acdb/api', '-I', gs / 'acdb/inc', '-I', gs / 'ar_osal/api',
                '-I', BOARD / 'scripts', *sorted((gs / 'acdb/src').glob('*.c')),
                *(osal / f'ar_osal_{x}.c' for x in ('file_io', 'heap', 'string', 'mem_op', 'mutex', 'log')),
                tmp / 'mic.c', '-o', tmp / 'export'], check=True)
        sp.run([tmp / 'export'], cwd=tmp, check=True, stdout=sp.PIPE)
        graph = ACDB['check_file'](tmp / 'mic-graph.bin', GRAPH, 1392)
        init = ACDB['check_file'](tmp / 'mic-cal.bin', CAL, 784)
        report = inspect_graph(graph.read_bytes(), init.read_bytes())
        for src in (graph, init):
            target = dest / src.name
            if target.exists():
                check(target.read_bytes() == src.read_bytes(), f'refusing to overwrite {target}')
            else:
                with target.open('xb') as f:
                    f.write(src.read_bytes())
    return report


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--boot', help='optional archived PLR110 boot ID')
    cli.add_argument('--odm-etc', type=Path, default=SCRATCH / 'radio/odm-unpacked/etc')
    cli.add_argument('--graphservices', type=Path, default=SCRATCH / 'coordinator/audioreach-graphservices')
    cli.add_argument('--export', type=Path, help='optional output directory for verified private ACDB data')
    cli.add_argument('--require-input', action='store_true', help='fail on missing capture source markers')
    args = cli.parse_args()
    report = {'current': current_tree(), 'odm': board_route(args.odm_etc),
              'physical_capture': 'unverified'}
    if args.boot:
        report['archive'] = archived(args.boot)
    if args.export:
        tx = export_route(args.odm_etc, args.graphservices.resolve(), args.export)
        tx['default_format_matches_odm'] = tx['initial_pcm'] == report['odm']['default_pcm']
        report['acdb'] = tx
    print(json.dumps(report, indent=2))
    markers = report['current']['pinned_source_markers']
    return int(args.require_input and not all(markers[key] for key in
               ('hal_read_input', 'input_map', 'input_start_stop', 'dsp_read_done')))


if __name__ == '__main__':
    sys.exit(main())
