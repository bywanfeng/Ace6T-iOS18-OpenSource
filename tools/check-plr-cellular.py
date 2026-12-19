#!/usr/bin/env python3
"""Read-only PLR110 full74 cellular evidence, using only one archived boot at a time.

Output contains aggregate counts, LF-based line numbers and fixed labels only.
Exit 0 means the archive was read, never that a SIM, device ID or call worked.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import struct
import subprocess
import sys
import zlib

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'work/full74/out'
sys.path.insert(0, str(ROOT / 'port-full74/XnuPrelink'))
from kc_image import Image

MCOPY = ROOT / 'work/payload/mtools-4.0.50/mcopy'
PROCESSES = ('CommCenter', 'MobilePhone', 'WirelessRadioManagerd', 'callservicesd', 'wifid')
LOG_RULES = {
    'commcenter_exec': rb'PLR exec [0-9]+ CommCenter\b',
    'commcenter_watchdog_error': rb'ERROR: checkin with service: CommCenter\b',
    'commcenter_watchdog_ok': rb'watchdog poll for service CommCenter returned successfully',
    'baseband_data_directory': rb'/wireless/baseband_data\b',
    'transport_mentions': rb'\b(?:QMI|QRTR|QMUX|MPSS|modem|AppleBaseband\w*|QcomBaseband\w*)\b',
    'sim_mentions': rb'\b(?:UIM|SIM|SIMCard|SIMStatus)\b',
    'telephony_ui_mentions': rb'\b(?:MobilePhone|callservicesd|WirelessRadioManagerd)\b',
    'wifid_watchdog_unknown': rb'com\.apple\.wifid\.watchdog .*Unknown service name',
}


def check(ok, message):
    if not ok:
        raise ValueError(message)


def sha(b):
    return hashlib.sha256(b).hexdigest()


def read_json(path):
    return json.loads(path.read_bytes())


def read_payload(folder, boot):
    image = folder / 'boot.img'
    payload = boot['payload']
    start = 4096 + boot['stock_offset'] - payload['bytes']
    check(start == 0x801000 and boot['header_version'] == 4 and
          payload['bytes'] == 128 * 1024**2, 'unexpected full74 FAT layout')
    with image.open('rb') as f:
        check(image.stat().st_size == boot['image_bytes'] and
              hashlib.file_digest(f, 'sha256').hexdigest() == boot['image_sha256'],
              'boot.img digest/length mismatch')
        f.seek(start)
        check(sha(f.read(payload['bytes'])) == payload['sha256'], 'FAT digest mismatch')
    data = {}
    for name in ('kernel.macho', 'kernel.macho.adt', 'kernel.macho.gpuaddon'):
        key = 'EFI/UniXNU/Payloads/' + name
        raw = subprocess.check_output(
            [MCOPY, '-i', f'{image}@@{start}', '::/' + key, '-'],
            env=dict(os.environ, MTOOLSRC='/dev/null', TZ='UTC'), timeout=60)
        check(sha(raw) == payload['files'][key], f'{name} digest mismatch')
        data[name] = raw
    check(sha(data['kernel.macho']) == boot['kernel'], 'kernel digest mismatch')
    return data


def adt_nodes(raw):
    found = set()

    def walk(off, depth):
        n, children = struct.unpack_from('<II', raw, off)
        check(0 < n < 10000 and children < 10000 and depth < 128, 'bad ADT node')
        off += 8
        name = None
        for _ in range(n):
            key, size = struct.unpack_from('<32sI', raw, off)
            off += 36
            size &= 0xffffff
            if key.rstrip(b'\0') == b'name':
                name = raw[off:off+size].rstrip(b'\0').decode()
            off += (size + 3) & ~3
        check(name is not None and off <= len(raw), 'bad ADT properties')
        found.add(name)
        for _ in range(children):
            off = walk(off, depth+1)
        return off

    check(walk(0, 0) == len(raw), 'trailing ADT bytes')
    return found


def addon(raw):
    magic, count, reserved, size = struct.unpack_from('<8sIIQ', raw)
    check(magic == b'NGPUADD2' and not reserved and size == len(raw), 'bad NGPUADD2')
    offset, files = 24, {}
    for _ in range(count):
        n, _, unpacked, packed = struct.unpack_from('<IIQQ', raw, offset)
        offset += 24
        check(1 < n <= 160 and raw[offset+n-1:offset+n] == b'\0', 'bad NGPUADD2 name')
        key = raw[offset:offset+n-1].decode('ascii')
        offset += (n + 7) & ~7
        check(key not in files and packed and offset+packed <= size, 'bad NGPUADD2 entry')
        files[key] = None
        if key in ('xpc/launchd.plist', 'etc/logdump/processes.txt'):
            check(unpacked <= 16 * 1024**2, 'invalid archive metadata size')
            stream = zlib.decompressobj()
            b = stream.decompress(raw[offset:offset+packed], unpacked+1)
            check(stream.eof and not stream.unused_data and len(b) == unpacked,
                  'bad NGPUADD2 compressed metadata')
            files[key] = b
        offset += (packed + 7) & ~7
    check(offset == size, 'trailing NGPUADD2 bytes')
    return files


def selectors(files, nodes):
    jobs = plistlib.loads(files['xpc/launchd.plist'])['LaunchDaemons']
    prefix = '/System/Library/LaunchDaemons/com.apple.'
    cell = jobs[prefix + 'CommCenter.plist']
    other = jobs[prefix + 'CommCenter-noncellular.plist']
    wifi = jobs[prefix + 'wifid.plist']
    match = (cell.get('_LimitLoadToDeviceTree') == other.get('_LimitLoadFromDeviceTree') ==
             'baseband' and not any(j.get('Disabled') for j in (cell, other)))
    expected = 'cellular' if 'baseband' in nodes else 'noncellular'
    labels = [j['MachServices'] for j in (cell, other)]
    options = wifi.get('_LimitLoadToDeviceTree', [])
    if isinstance(options, str):
        options = [options]
    return {
        'adt_baseband': 'baseband' in nodes,
        'commcenter_static_prediction_only': expected if match else 'unknown',
        'same_label_and_program': (cell['Label'], cell['ProgramArguments'][0]) ==
                                  (other['Label'], other['ProgramArguments'][0]),
        'same_watchdog_service': all('com.apple.commcenter.oswatchdog' in j for j in labels),
        'cellular_only_services': sorted(set(labels[0]) - set(labels[1])),
        'wifid_static_selector_matches': bool(nodes.intersection(options)) if options else None,
    }


def logs(raw, live=False):
    rows = list(enumerate(raw.split(b'\n'), 1))
    if live:
        rows = [(i, line) for i, line in rows if re.match(rb'^\S+\s+XNU\s', line)]
    counts = {}
    for key, rule in LOG_RULES.items():
        regex = re.compile(rule, re.I)
        hits = [i for i, line in rows if regex.search(line)]
        counts[key] = {'count': len(hits)}
        if hits:
            counts[key].update(first=hits[0], last=hits[-1])
    return counts


def inspect(token):
    if token in ('pending', 'touch-staged', 'staged'):
        token = (OUT / token).read_text().strip()
    check(re.fullmatch(r'[0-9a-f]{16}', token), 'expected full boot nonce')
    folder = OUT / token
    boot = read_json(folder / 'boot.json')
    check(boot['nonce'] == token and boot['machine'] == 'PLR110', 'archive identity mismatch')
    data = read_payload(folder, boot)
    kernel = data['kernel.macho']
    entries = Image(kernel).entries
    check(entries, 'kernel is not a fileset')
    nodes = adt_nodes(data['kernel.macho.adt'])
    files = addon(data['kernel.macho.gpuaddon'])
    cfg = files.get('etc/logdump/processes.txt', b'')
    configured = cfg.decode().splitlines()
    report = {
        'boot': token, 'image_sha256': boot['image_sha256'],
        'fileset_entries': len(entries),
        'radio_fileset_matches': sorted(e for e in entries if
            re.search(r'baseband|modem|cellular|telephony|qrtr|iopcifamily', e, re.I)),
        'kernel_string_hints_only': {s: s.encode() in kernel for s in
                                     ('QcomBaseband', 'coachz_modem', 'coachz_baseband')},
        'modem_named_fw_entries': sum(bool(re.match(r'fw/.*(?:mpss|modem)', k, re.I)) for k in files),
        'logdump_config_present': bool(cfg),
        'literal_backslash_n': b'\\n' in cfg,
        'logdump_configured': [p for p in PROCESSES if p in configured],
        'static': selectors(files, nodes),
        'archive_logs': {},
        'hardware_status': dict.fromkeys(('sim', 'star_hash_06_hash', 'outgoing_voice'), 'unverified'),
    }
    if any((folder / k).exists() for k in ('xnu.log', 'live.log')):
        receipt = read_json(folder / 'submitted.json')
        result = read_json(folder / 'boot-result.json')
        check(receipt['requested_nonce'] == result['boot_id'] == token and
              receipt['image'] == result['image'] == boot['image_sha256'] and
              receipt['kernel'] == boot['kernel'] and result['simulation'] is False,
              'cannot correlate logs with a submitted non-simulated boot')
        for name in ('xnu.log', 'live.log'):
            if (folder / name).is_file():
                raw = (folder / name).read_bytes()
                if name == 'xnu.log':
                    meta = read_json(folder / 'xnu-usb.json')
                    check(meta['boot_id'] == token and meta['bytes'] == len(raw),
                          'inconsistent XNU capture metadata')
                report['archive_logs'][name] = logs(raw, name == 'live.log')
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('boot', help='16-digit boot ID, pending, staged, or touch-staged')
    try:
        print(json.dumps(inspect(parser.parse_args().boot), indent=2))
    except (KeyError, ValueError, OSError, subprocess.SubprocessError, struct.error,
            zlib.error, plistlib.InvalidFileException) as exc:
        sys.exit(f'cellular archive audit failed: {exc}')
