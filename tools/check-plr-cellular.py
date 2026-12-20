#!/usr/bin/env python3
"""Read-only PLR110 full74 cellular evidence, using only one archived boot at a time.

Output contains aggregate counts, LF-based line numbers and fixed labels only.
Exit 0 means the archive was read, never that a SIM, device ID or call worked.
"""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import plistlib
import re
import stat
import struct
import subprocess
import sys
import zlib

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'work/full74/out'
sys.path.insert(0, str(ROOT / 'work/full74'))
sys.path.insert(0, str(ROOT / 'port-full74/XnuPrelink'))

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


# The primary CDC stream can be 32 GiB. The display adds timestamps and JSON
# escaping, so its actual file length is checked independently of the raw cap.
MAX_RAW = 32 * 1024**3
READ_SIZE = 64 * 1024
MAX_ROW = 4096
MAX_MESSAGE = 64 * 1024
LIVE_XNU = re.compile(rb'^[^ \t\r\n]{1,32}[ \t]+XNU[ \t]+')
FXLOG = re.compile(rb'^FXLOG +(?:[0-9]{1,10}\.[0-9]{3}|\[redacted\]\.000) '
                   rb'([A-Za-z][A-Za-z0-9_.-]{0,46})\[[0-9]{1,6}\](?: |$)')
RULES = {key: re.compile(pattern, re.I) for key, pattern in LOG_RULES.items()}
WATCHDOG = re.compile(rb'^watchdogd\b', re.I)
MENTIONS = ('transport_mentions', 'sim_mentions', 'telephony_ui_mentions')
SOURCES = {p.encode(): p for p in PROCESSES}
TELEPHONY = set(PROCESSES[1:4])


def _lines(reader, stats, digest, allow_tail, limit):
    """One physical LF record at a time. Never parse slices of a rejected record."""
    prefix = b''
    length = 0
    while True:
        block = reader.read(READ_SIZE)
        if not block:
            break
        stats['bytes'] += len(block)
        check(len(block) <= READ_SIZE and stats['bytes'] <= limit, 'capture exceeds size bound')
        if digest:
            digest.update(block)
        chunks = block.split(b'\n')
        for part in chunks[:-1]:
            length += len(part)
            stats['lines'] += 1
            if length > MAX_ROW:
                stats['oversized'] += 1
                yield None
            else:
                yield (prefix+part).rstrip(b'\r')
            prefix, length = b'', 0
        length += len(chunks[-1])
        if length <= MAX_ROW:
            prefix += chunks[-1]
    stats['trailing_bytes'] = length
    # Legacy in-memory logs() allowed one final record without a terminator.
    # An incomplete capture on disk never gets this compatibility treatment.
    if length and allow_tail:
        stats['lines'] += 1
        if length > MAX_ROW:
            stats['oversized'] += 1
            yield None
        else:
            yield prefix.rstrip(b'\r')


def stream_logs(reader, live=False, *, digest=None, allow_tail=False, limit=MAX_RAW):
    """Return the legacy counters plus bounded, label-only provenance."""
    import plrui
    counts = {k: {'count': 0} for k in LOG_RULES}
    messages = plrui.Messages()
    stats = dict(role='display_only' if live else 'raw_capture', bytes=0, lines=0,
                 trailing_bytes=0, oversized=0, oversized_messages=0, display_json=0,
                 ignored_embedded_frames=0, fxlog_records=0, fxui_records=0,
                 sources={kind: dict.fromkeys(PROCESSES, 0) for kind in ('FXLOG', 'FXUI')},
                 quoted={kind: dict.fromkeys(MENTIONS, 0) for kind in ('FXLOG', 'FXUI')})

    def hit(key):
        entry = counts[key]
        if not entry['count']:
            entry['first'] = stats['lines']
        entry['count'] += 1
        entry['last'] = stats['lines']

    def message(kind, source, body):
        # Never output untrusted labels, bodies, timestamps or identifiers.
        # A process name in another process's message cannot establish its presence.
        label = SOURCES.get(source)
        if label:
            stats['sources'][kind][label] += 1
            if label in TELEPHONY:
                hit('telephony_ui_mentions')
        for key in MENTIONS:
            if RULES[key].search(body):
                stats['quoted'][kind][key] += 1

    for row in _lines(reader, stats, digest, allow_tail, limit):
        if row is None:
            messages.drop()
            continue
        if live:
            prefix = LIVE_XNU.match(row)
            if not prefix:
                continue
            row = row[prefix.end():]
        if row.startswith(b'FXUI '):
            if live and row.startswith(b'FXUI {'):
                # LocalView's JSON is a rendering of an already counted raw message.
                stats['display_json'] += 1
                continue
            msg = messages.feed(row)
            # v2 has no fixed total message length. Bound the accumulator even
            # when a damaged emitter never marks a final fragment.
            if len(messages.bytes) > MAX_MESSAGE:
                messages.drop()
                stats['oversized_messages'] += 1
            elif msg:
                source = msg['source'].encode('utf-8', 'surrogateescape')
                body = msg['text'].encode('utf-8', 'surrogateescape')
                if len(body) + (len(source)+1 if msg['source_id'] == len(plrui.NAMES) else 0) > MAX_MESSAGE:
                    stats['oversized_messages'] += 1
                    continue
                stats['fxui_records'] += 1
                message('FXUI', source, body)
            continue
        if row.startswith(b'FXLOG '):
            if row.startswith((b'FXLOG local stream open ', b'FXLOG stream open ')):
                messages.restart()
            header = FXLOG.match(row)
            if header:
                stats['fxlog_records'] += 1
                message('FXLOG', header[1], row[header.end():])
            continue
        # Lost line boundaries must not turn a UI quote into an independent event.
        low = row.lower()
        if b'fxlog' in low or b'fxui' in low:
            stats['ignored_embedded_frames'] += 1
            continue
        if low.startswith(b'plr exec ') and RULES['commcenter_exec'].match(row):
            hit('commcenter_exec')
        if WATCHDOG.match(row):
            for key in ('commcenter_watchdog_error', 'commcenter_watchdog_ok', 'wifid_watchdog_unknown'):
                if RULES[key].search(row):
                    hit(key)
        if b'/wireless/baseband_data' in low and RULES['baseband_data_directory'].search(row):
            hit('baseband_data_directory')
        for key in MENTIONS:
            if RULES[key].search(row):
                hit(key)
    messages.drop()
    stats['fragments'] = dict(messages.count)
    return counts, stats


def logs(raw, live=False):
    """Backward-compatible counters for previously captured bytes."""
    return stream_logs(io.BytesIO(raw), live, allow_tail=True)[0]


def _capture(path, meta=None):
    live = path.name == 'live.log'
    initial = path.lstat()
    check(stat.S_ISREG(initial.st_mode), 'expected regular log file')
    size = initial.st_size
    if not live:
        check(size <= MAX_RAW and meta is not None and type(meta.get('bytes')) is int
              and meta['bytes'] == size, 'inconsistent XNU capture metadata')
    digest = hashlib.sha256() if not live and 'sha256' in meta else None

    def same(current):
        return (os.path.samestat(initial, current) and current.st_size == size
                and current.st_mtime_ns == initial.st_mtime_ns and current.st_ctime_ns == initial.st_ctime_ns)

    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    with os.fdopen(fd, 'rb') as f:
        check(same(os.fstat(fd)), 'capture changed before reading')
        counts, stats = stream_logs(f, live, digest=digest, limit=size)
        check(stats['bytes'] == size and same(os.fstat(fd)) and same(path.lstat()),
              'capture changed while reading')
    if digest:
        check(digest.hexdigest() == meta['sha256'], 'XNU capture SHA-256 mismatch')
    stats['sha256_verified'] = bool(digest)
    return counts, stats


def inspect(token):
    if token in ('pending', 'touch-staged', 'staged'):
        token = (OUT / token).read_text().strip()
    check(re.fullmatch(r'[0-9a-f]{16}', token), 'expected full boot nonce')
    folder = OUT / token
    boot = read_json(folder / 'boot.json')
    check(boot['nonce'] == token and boot['machine'] == 'PLR110', 'archive identity mismatch')
    data = read_payload(folder, boot)
    kernel = data['kernel.macho']
    # The frame decoder also runs from a source-only checkout. Only the
    # full local image audit requires the pinned XnuPrelink implementation.
    from kc_image import Image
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
        'archive_logs': {}, 'archive_sources': {}, 'authoritative_log': None,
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
            path = folder / name
            if path.exists() or path.is_symlink():
                meta = None
                if name == 'xnu.log':
                    meta = read_json(folder / 'xnu-usb.json')
                    check(meta['boot_id'] == token, 'inconsistent XNU capture metadata')
                    report['authoritative_log'] = name
                counts, sources = _capture(path, meta)
                if meta is not None:
                    check(meta == read_json(folder / 'xnu-usb.json'), 'capture metadata changed')
                report['archive_logs'][name] = counts
                report['archive_sources'][name] = sources
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('boot', help='16-digit boot ID, pending, staged, or touch-staged')
    try:
        print(json.dumps(inspect(parser.parse_args().boot), indent=2))
    except (KeyError, ValueError, OSError, subprocess.SubprocessError, struct.error,
            zlib.error, plistlib.InvalidFileException) as exc:
        sys.exit(f'cellular archive audit failed: {exc}')
