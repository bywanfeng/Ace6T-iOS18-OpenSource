#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Bounded LF, source attribution and replay tests. All large fixtures are virtual."""
import argparse
from hashlib import sha256
import io
import json
from pathlib import Path
import resource
import runpy
import tempfile

ROOT = Path(__file__).resolve().parents[3]
api = runpy.run_path(str(ROOT/'tools/check-plr-cellular.py'))
logs, scan, capture = (api[k] for k in ('logs', 'stream_logs', '_capture'))
READ, CAP = api['READ_SIZE'], api['MAX_RAW']
EXEC = b'PLR exec 7 CommCenter'
GOOD = b'watchdogd: watchdog poll for service CommCenter returned successfully'
BAD = b'watchdogd: ERROR: checkin with service: CommCenter'
STAMP = b'12:34:56.789  XNU    '
SECRET = b'private-label-canary'


class Pieces(io.BytesIO):
    def __init__(self, raw, width):
        super().__init__(raw)
        self.width = width

    def read(self, n=-1):
        assert n == READ
        return super().read(min(self.width, n))


def frame(payload, *, index=0, last=1, source=17, sequence=1):
    header = (f'FXUI v2 us=99 src={source} pid=33 n={sequence} type=400 mt=a tid=3 lv=00 '
              f'i={index} end={last} z=').encode()
    if not last:
        payload = payload.ljust(254-len(header)-3, b'x')
    row = header+f'{len(payload):02x} '.encode()+payload
    assert len(row) <= 254
    return row


def provenance():
    rows = [
        EXEC,
        b'FXLOG 1.234 callservicesd[9] '+EXEC+b' QMI UIM '+GOOD,
        GOOD,
        frame(b'QMI UIM '+EXEC+b' '+SECRET, last=0),
        b'PLR MPSS v1 sample=0 result=6 items=12 state=0 restart=0',
        frame(b'\\x0aMobilePhone '+BAD, index=1),
        b'FXUI v1 us=10 src=21 pid=4 n=1 k=1 i=0 end=1 cut=0 '+GOOD,
        frame(SECRET+b'\\x00'+BAD, source=43),
        b'prefix FXUI '+EXEC+b' UIM',
        BAD,
        b'watchdogd: FXLOG 1.234 wifid[3] '+GOOD,
        b'FXLOG 1.345 wifid[2] '+BAD+b' MobilePhone /wireless/baseband_data',
        b'garbage '+EXEC,
        b'FXUI invalid '+BAD+b' SIM QRTR',
        frame(b'', sequence=2, last=2),
    ]
    raw = b'\r\n'.join(rows)+b'\r\n'
    baseline, details = scan(io.BytesIO(raw))
    assert baseline == logs(raw) and len(baseline) == 8
    assert baseline['commcenter_exec'] == dict(count=1, first=1, last=1)
    assert baseline['commcenter_watchdog_ok'] == dict(count=1, first=3, last=3)
    assert baseline['commcenter_watchdog_error'] == dict(count=1, first=10, last=10)
    assert baseline['transport_mentions'] == dict(count=1, first=5, last=5)
    assert baseline['telephony_ui_mentions'] == dict(count=2, first=2, last=7)
    for key in ('sim_mentions', 'baseband_data_directory', 'wifid_watchdog_unknown'):
        assert baseline[key] == {'count': 0}
    assert details['fxui_records'] == 4 and details['fxlog_records'] == 2
    assert details['sources']['FXUI']['CommCenter'] == 2
    assert details['sources']['FXUI']['MobilePhone'] == 1
    assert details['sources']['FXLOG']['callservicesd'] == 1
    assert details['fragments']['format_unavailable'] == 1
    assert details['fragments']['malformed'] == 1
    assert details['ignored_embedded_frames'] == 2
    assert all(v == 1 for by_source in details['quoted'].values() for v in by_source.values())
    assert SECRET not in json.dumps(details).encode()
    for width in (1, 2, 5, 37, 128, 254, 4096):
        assert scan(Pieces(raw, width)) == (baseline, details)
    assert logs(EXEC)['commcenter_exec']['count'] == 1
    partial, p = scan(Pieces(EXEC, 2))
    assert p['trailing_bytes'] == len(EXEC) and partial['commcenter_exec']['count'] == 0
    display = b'00:00:00.000  MU   '+EXEC+b'\n'+STAMP+b'FXUI {"text":"'+GOOD+b' QMI"}\n'+STAMP+EXEC+b'\n'
    view, d = scan(Pieces(display, 1), True)
    assert d['role'] == 'display_only' and d['display_json'] == 1
    assert view['commcenter_exec'] == dict(count=1, first=3, last=3)
    assert sum(s['count'] for s in view.values()) == 1
    print('PASS eight legacy counters, fragmented FXUI, quoted FXLOG, trusted origins and display separation')


def malformed():
    incomplete = frame(b'QMI', last=0)+b'\n'
    end = frame(EXEC, index=1)+b'\n'
    for joiner in (b'FXLOG local stream open all=1\n', b'FXUI invalid\n', b'x'*(READ+1)+b'\n'):
        counts, d = scan(Pieces(incomplete+joiner+end+incomplete, 7))
        assert d['fxui_records'] == 0 and d['fragments']['incomplete'] == 2
        assert d['fragments']['orphan'] == 1 and not any(s['count'] for s in counts.values())
    too_large = b'\n'.join(frame(b'', index=i, last=0) for i in range(500))
    raw = too_large+b'\n'+frame(EXEC, index=500)+b'\n'+frame(b'\x43', sequence=3)+b'\n'
    counts, d = scan(Pieces(raw, 217))
    assert d['oversized_messages'] == 1 and d['fxui_records'] == 1
    assert not any(s['count'] for s in counts.values())
    counts, d = scan(Pieces(b'a'*(READ*2)+EXEC+b'\n'+GOOD+b'\n', 29))
    assert d['oversized'] == 1 and counts['commcenter_exec']['count'] == 0
    assert counts['commcenter_watchdog_ok'] == dict(count=1, first=2, last=2)
    print('PASS bounded partial tails, oversized rows, orphaned fragments and message-size rejection')


def rejected(action):
    try:
        action()
    except ValueError:
        return
    raise AssertionError('accepted invalid capture')


def files():
    with tempfile.TemporaryDirectory(prefix='plr-cell-') as tmp:
        raw = EXEC+b'\n'+GOOD
        path = Path(tmp)/'xnu.log'
        path.write_bytes(raw)
        meta = {'bytes': len(raw), 'sha256': sha256(raw).hexdigest()}
        values, stats = capture(path, meta)
        assert stats['sha256_verified'] and values['commcenter_watchdog_ok']['count'] == 0
        rejected(lambda: capture(path, {**meta, 'bytes': len(raw)-1}))
        rejected(lambda: capture(path, {**meta, 'sha256': '0'*64}))
        rejected(lambda: scan(io.BytesIO(raw), limit=len(raw)-1))
        link = Path(tmp)/'live.log'
        link.symlink_to(path)
        rejected(lambda: capture(link))
    print('PASS length, digest, per-read cap and regular-file verification')


def stress():
    class LongRow:
        def __init__(self, tail):
            self.fill = b'x'*READ
            self.remaining = CAP-len(tail)
            self.tail = tail

        def read(self, size):
            assert size == READ
            if self.remaining:
                n = min(size, self.remaining)
                self.remaining -= n
                return self.fill[:n]
            last, self.tail = self.tail, b''
            return last

    for live in (False, True):
        stream = LongRow(b'\n'+(STAMP if live else b'')+EXEC+b'\n')
        counts, d = scan(stream, live)
        assert d['bytes'] == CAP == 32*1024**3 and d['oversized'] == 1
        assert counts['commcenter_exec'] == dict(count=1, first=2, last=2)
        print('PASS synthetic 32 GiB oversized-line stream', d['role'],
              'ru_maxrss (host units)', resource.getrusage(resource.RUSAGE_SELF).ru_maxrss, flush=True)


def local():
    report = api['inspect']('9cd56ad020ba9e18')
    assert report['authoritative_log'] == 'xnu.log'
    assert report['archive_sources']['xnu.log']['sha256_verified']
    assert report['archive_sources']['live.log']['role'] == 'display_only'
    expected = {
        'commcenter_exec': (1, 705, 705, 1311, 1311),
        'commcenter_watchdog_error': (5, 883, 2426, 1489, 3032),
        'commcenter_watchdog_ok': (228, 2720, 20398, 3326, 21001),
        'transport_mentions': (10, 191, 626, 798, 1233),
        'telephony_ui_mentions': (52, 698, 19983, 1304, 20587),
    }
    for name, shift in [('xnu.log', 1), ('live.log', 3)]:
        counts = report['archive_logs'][name]
        for key, value in counts.items():
            row = expected.get(key)
            assert value == (dict(count=row[0], first=row[shift], last=row[shift+1]) if row else {'count': 0})
    sources = report['archive_sources']['xnu.log']['sources']['FXLOG']
    assert sources == dict(CommCenter=348, callservicesd=44, WirelessRadioManagerd=8, MobilePhone=0, wifid=2966)
    assert set(report['hardware_status'].values()) == {'unverified'}
    print('PASS R59 archive provenance, all legacy counts, first and last lines, and fixed source labels')


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('Run without -O')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--local', action='store_true')
    parser.add_argument('--stress', action='store_true')
    args = parser.parse_args()
    provenance()
    malformed()
    files()
    if args.stress:
        stress()
    if args.local:
        local()
