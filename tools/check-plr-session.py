#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline, aggregate-only PLR110 capture audit. No device or live.log access.

The global submit and display counters are sampled. Neither measures panel FPS.
Times are host receipt times. FXLOG seconds are local to its emitting process.
A continuation is a separate capture, never proof of an uninterrupted boot.
"""
import argparse
from collections import Counter
from contextlib import contextmanager
from datetime import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import statistics
import sys

WORK = Path(__file__).resolve().parents[1] / 'work'
LEGACY = 'f32ca18d2e079845'
CAP = 64 * 1024 * 1024
LOCAL_CAP_V1 = 512 * 1024 * 1024
LOCAL_CAP = 32 * 1024**3
LOCAL_PROFILE = 'plr-local-ui-v1'
LOCAL_FREE_RESERVE = 2 * 1024**3
MAX_RX_LINE = 512
MAX_LINE = 4096  # Bound aggregate parsing only. Hash and index all bytes verbatim.
BANNER = b'PLR XNU USB CDC ACM v1'
MATCHED = (1, 16, 64, 512)
UI = ('backboardd', 'SpringBoard')
FX = re.compile(rb'^FXLOG\s+(\d{1,7}\.\d{3})\s')
MESSAGE = re.compile(rb'FX(?:UI|LOG)')
# Independent of the live alarm, which intentionally also fires on an
# unfinished prefix. A terminal panic audit needs a complete kernel header.
PANIC = re.compile(rb'^(PLR FIRST )?panic\(cpu [0-9]{1,3} caller 0x[0-9a-fA-F]{1,16}\):'
                   rb'[ \t]*[^\x00\r\n \t][^\x00\r\n]*$')
COPY = re.compile(rb'^PLR copy F(\d{1,10}) src=[0-9a-f]+ dst=[0-9a-f]+ '
                  rb'prep_us=(\d{1,9}) copy_us=(\d{1,9}) total_us=(\d{1,9}) a829=([01])\b')
SUBMIT = re.compile(rb'^ACE6T_GPU submit #(\d{1,10}) proc=(\w+)')
EXIT = re.compile(rb'^PLR exit request \d+ (SpringBoard|backboardd|cameracaptured) wait-status=([0-9a-f]{1,8})\b')
EXEC = re.compile(rb'^PLR exec \d+ (SpringBoard|backboardd)\b')
CHECK = re.compile(rb'^watchdogd.{0,150}watchdog poll for service (SpringBoard|backboardd) '
                   rb'returned successfully.{0,40}?([0-9]{1,9}) successful checkins\b')
ERROR = re.compile(rb'^watchdogd.{0,150}ERROR: checkin with service: (SpringBoard|backboardd)\b')
APFS = re.compile(rb'^\s*(obj_checksum_verify|nx_corruption_detected_int|obj_read|obj_write_prepare|'
                  rb'fs_map_file_offset_ext|prepare_write_and_lock|fs_tx_enter_internal|tx_flush_thread|'
                  rb'apfs_find_gaps_middle_out):\d+\b')
# This archive verifier also runs standalone, outside the current collector.
# Match error fields, not arbitrary transaction numbers, disk blocks or XIDs.
EILSEQ = re.compile(rb'\b(?:err(?:or)?|errno)[ =:]+92\b|\bIllegal byte sequence\(92\)|'
                    rb'\berror (?:setting mapping for write|deleting old mapping) 92\b|\btx_flush\(\d+\) failed, 92,', re.I)
NO_SPACE = re.compile(rb'\bENOSPC\b|\bNo space left on device\(28\)|\b(?:err(?:or)?|errno)[ =:]+28\b|'
                      rb'\berror (?:setting mapping for write|deleting old mapping) 28\b|\btx_flush\(\d+\) failed, 28,', re.I)


class Invalid(Exception):
    """Only fixed messages may reach stdout."""


def require(condition, label):
    if not condition:
        raise Invalid(label)


@contextmanager
def local_file(folder, name, limit):
    # Fixed filenames inside the workspace only. Refuse symlinks, FIFOs and
    # device nodes before opening, even for a caller-supplied continuation.
    p = Path.cwd() / folder / name
    require(p.is_relative_to(WORK) and '..' not in p.parts, 'unsafe_path')
    parent = WORK.parent
    for component in p.relative_to(parent).parts[:-1]:
        parent /= component
        require(stat.S_ISDIR(parent.lstat().st_mode), 'unsafe_directory')
    before = p.lstat()
    require(stat.S_ISREG(before.st_mode) and 0 < before.st_size <= limit, 'unsafe_file')
    fd = os.open(p, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    with os.fdopen(fd, 'rb') as f:
        require(os.path.samestat(before, os.fstat(fd)), 'file_changed')
        yield f, before.st_size
        after = os.fstat(fd)
        require((before.st_size, before.st_mtime_ns) == (after.st_size, after.st_mtime_ns)
                and os.path.samestat(after, p.lstat()), 'file_changed')


def read_local(folder, name, limit, *, digest_only=False):
    with local_file(folder, name, limit) as (f, size):
        if digest_only:
            h = hashlib.sha256()
            for buf in iter(lambda: f.read(1024 * 1024), b''):
                h.update(buf)
            require(f.tell() == size, 'file_changed')
            return size, h.hexdigest()
        result = f.read(size + 1)
        require(len(result) == size, 'file_changed')
        return result


def unique(pairs):
    result = dict(pairs)
    require(len(result) == len(pairs), 'duplicate_key')
    return result


def metadata(folder, name):
    return json.loads(read_local(folder, name, 8 * 1024**2), object_pairs_hook=unique)


def timestamp(s):
    d = datetime.fromisoformat(s)
    require(d.tzinfo is not None, 'naive_clock')
    return d


def validate_primary(folder, token, meta, *, report=None):
    boot = metadata(folder, 'boot.json')
    receipt = metadata(folder, 'submitted.json')
    if report is None:
        report = metadata(folder, 'boot-result.json')
    require(boot['machine'] == 'PLR110' and boot['donor'] == 'D74AP' and boot['build'] == '22G100'
            and token == boot['nonce'] == receipt['requested_nonce'] == report['boot_id'] == meta['boot_id']
            and re.fullmatch('[0-9a-f]{64}', boot['kernel']) and boot['kernel'] == receipt['kernel']
            and boot['image_sha256'] == receipt['image'] == report['image'], 'identity_mismatch')
    require(report['simulation'] is False and boot.get('simulation', False) is False
            and receipt.get('simulation', False) is False and not os.path.lexists(folder/'SIMULATION.txt')
            and receipt['partition_writes_requested'] is False
            and receipt['mode'] == 'boot-and-serve' and receipt['phase'] == 'fastboot-boot'
            and report['phase'] == 'xnu-cdc' and report['outcome'] in ('capture-ended', 'panic-observed')
            and json.dumps(report['capture'],sort_keys=True) == json.dumps(meta,sort_keys=True)
            and type(report['xnu']['bytes']) is int and report['xnu']['bytes'] == meta['bytes']
            and timestamp(receipt['when']) <= timestamp(meta['started'])
            and timestamp(meta['updated']) <= timestamp(report['updated']),
            'receipt_mismatch')
    require(read_local(folder, 'boot.img', 512 * 1024**2, digest_only=True) ==
            (boot['image_bytes'], boot['image_sha256']), 'image_mismatch')
    return boot['image_sha256']


def validate_outcome(report, rows):
    """Bind the alarm, the captured location and the boot summary. No reason text is exported."""
    xnu, meta, actual = report['xnu'], rows.meta, rows.panics
    offsets = {k: v[0] for k,v in actual.items()}
    expected = {k+'_panic_offset':v for k,v in offsets.items()}
    if offsets:
        expected['panic_offset'] = offsets.get('first',offsets.get('raw'))
    observed = {k:v for k,v in meta.items() if k=='panic_offset' or k.endswith('_panic_offset')}
    require(all(type(v) is int for v in observed.values()) and observed==expected,
            'panic_offset_mismatch')
    require({k for k in xnu if k.endswith('_panic')} == {k+'_panic' for k in actual},
            'panic_report_mismatch')
    is_panic = report['outcome']=='panic-observed'
    require(bool(actual) == is_panic, 'capture_outcome_mismatch')
    if not is_panic:
        return None
    require(not rows.legacy and not rows.follow and not rows.partial
            and meta['state'] in ('disconnected','time-limit','size-limit','disk-limit')
            and report.get('desktop_confirmed') is None and 'error' not in meta,
            'unconfirmed_terminal_panic')
    for kind,(at,header) in actual.items():
        item = xnu[kind+'_panic']
        require(isinstance(item,dict) and type(item.get('offset')) is int and item['offset']==at
                and isinstance(item.get('text'),str)
                and item['text'].split('\n',1)[0].rstrip()==header,
                'panic_report_mismatch')
    return offsets


def capture_limit(folder, meta, follow, legacy):
    if legacy:
        require(not follow and 'sha256' not in meta and 'privacy' not in meta, 'invalid_legacy_capture')
    elif meta['privacy'] == LOCAL_PROFILE:
        require(not follow and re.fullmatch('[0-9a-f]{16}', folder.name)
                and meta['boot_id'] == folder.name, 'local_ui_identity')
        boot = metadata(folder, 'boot.json')
        payload = boot.get('payload', {})
        args = payload.get('kernel_args')
        require(boot.get('nonce') == folder.name and boot.get('machine') == 'PLR110'
                and boot.get('donor') == 'D74AP' and boot.get('build') == '22G100'
                and payload.get('gpuaddon_checks', {}).get('local_ui') is True
                and isinstance(args, list) and all(isinstance(s, str) for s in args)
                and [s for s in args if s.startswith('plr-ui-lag=')] == ['plr-ui-lag=1']
                and type(meta.get('byte_limit')) is int and meta['byte_limit'] in (LOCAL_CAP_V1, LOCAL_CAP)
                and (meta['byte_limit'] == LOCAL_CAP_V1 or meta.get('redacted_lines') == 0),
                'local_ui_not_enabled')
        return meta['byte_limit']
    else:
        require(meta['privacy'] == 'plr-v1', 'log_hash_or_privacy_mismatch')
    require(type(meta.get('byte_limit', CAP)) is int and meta.get('byte_limit', CAP) == CAP, 'unexpected_limit')
    return CAP


def capture_size(meta, cap):
    require(type(meta['bytes']) is int and 0 < meta['bytes'] <= cap
            and (meta['state'] != 'size-limit' or meta['bytes'] == cap)
            and all(type(meta.get(k, 0)) is int for k in ('max_gap_ns', 'after_gap_offset')),
            'capture_size_mismatch')


class ReceiptRows:
    """Re-readable, bounded iterator. A second pass rechecks both digests.

    The primary scan validates the full files before releasing any record to
    a consumer. RX timestamps belong to the read completing each line. A local
    FXUI payload must never become a diagnostic match inside that payload.
    """
    def __init__(self, folder, meta, cap, follow, legacy):
        self.folder, self.meta, self.cap = folder, meta, cap
        self.follow, self.legacy = follow, legacy
        self.fingerprint = self.last_anchor = None
        self.panics = {}
        self.lines = self.oversized = self.partial = 0

    def __iter__(self):
        folder, meta, cap = self.folder, self.meta, self.cap
        sha, timing = hashlib.sha256(), hashlib.sha256()
        offset = previous = max_gap = after_gap = banners = partial = count = oversized = 0
        panics = {}
        tail = carry = b''
        last = anchor = None
        # A callback can deliver as little as one byte. Each row is still
        # nonempty, bounded and tied to a distinct span of the unchanged log.
        with local_file(folder, 'xnu.log', cap) as (raw, size), \
                local_file(folder, 'xnu-rx.jsonl', MAX_RX_LINE * size) as (index, index_size):
            require(meta['bytes'] == size, 'byte_or_banner_mismatch')
            while entry := index.readline(MAX_RX_LINE+1):
                require(len(entry) <= MAX_RX_LINE and entry.endswith(b'\n'), 'invalid_rx_line')
                timing.update(entry)
                r = json.loads(entry, object_pairs_hook=unique)
                require(isinstance(r, dict) and set(r) == {'offset', 'monotonic_ns', 'size', 'received'},
                        'invalid_rx_fields')
                length, tick = r['size'], r['monotonic_ns']
                when = timestamp(r['received'])
                require(type(length) is int and type(tick) is int and type(r['offset']) is int
                        and r['offset'] == offset and 0 < length <= 65536 and tick > previous
                        and offset + length <= size, 'invalid_rx_span')
                if last is not None:
                    require(when >= last, 'clock_regressed')
                    if tick - previous > max_gap:
                        max_gap, after_gap = tick - previous, offset
                else:
                    require(r['received'] == meta['first_byte'], 'first_byte_mismatch')
                previous, last = tick, when
                buf = raw.read(length)
                require(len(buf) == length, 'file_changed')
                sha.update(buf)
                if cap == CAP:
                    span = tail + buf
                    banners += span.count(BANNER)
                    tail = span[1-len(BANNER):]
                offset += length
                start = 0
                while start < length:
                    stop = buf.find(b'\n', start)
                    end = length if stop < 0 else stop
                    partial += end - start
                    if partial <= MAX_LINE + 1:
                        carry += buf[start:end]
                    if stop < 0:
                        break
                    count += 1
                    line = carry.rstrip(b'\r') if partial <= MAX_LINE + 1 else b''
                    if partial > MAX_LINE + 1 or len(line) > MAX_LINE:
                        line = b''
                        oversized += 1
                    # A local message may quote the banner. Only standalone
                    # records count for this profile. Never alter xnu.log.
                    if cap != CAP and line == BANNER:
                        banners += 1
                    if (len(panics)<2 and line.startswith((b'PLR FIRST panic(cpu',b'panic(cpu'))
                            and (m:=PANIC.fullmatch(line))):
                        kind = 'first' if m[1] else 'raw'
                        at = offset-length+end-partial
                        head = line[:521 if m[1] else 511].decode('utf-8','replace').rstrip()
                        panics.setdefault(kind,(at,head))
                    if m := FX.match(line):
                        anchor = count, float(m[1]), when
                    yield count, line, tick, when
                    carry = b''
                    partial = 0
                    start = end + 1
            require(offset == size and index.tell() == index_size and last == timestamp(meta['last_byte'])
                    and max_gap == meta.get('max_gap_ns', 0) and after_gap == meta.get('after_gap_offset', 0),
                    'rx_timing_mismatch')
        require(count and banners == int(not self.follow), 'byte_or_banner_mismatch')
        if not self.legacy:
            require(type(meta['redacted_lines']) is int and 0 <= meta['redacted_lines'] <= count + 1
                    and meta['sha256'] == sha.hexdigest(), 'log_hash_or_privacy_mismatch')
        require(metadata(folder, 'xnu-usb.json') == meta, 'capture_changed')
        fingerprint = sha.digest(), timing.digest()
        require(self.fingerprint in (None, fingerprint), 'capture_changed')
        self.fingerprint = fingerprint
        self.panics = panics
        self.lines, self.oversized, self.partial, self.last_anchor = count, oversized, partial, anchor


def load_capture(folder, meta, *, follow=False, legacy=False):
    folder = Path(folder)
    require(meta['device_seen'] is True and meta['banner'] is (not follow)
            and meta.get('simulation', False) is False and 'timing_error' not in meta
            and meta['state'] in ('time-limit', 'size-limit', 'disk-limit', 'disconnected', 'receiving')
            and (follow or meta['state'] != 'receiving'), 'capture_incomplete')
    require(timestamp(meta['started']) <= timestamp(meta['attached']) <= timestamp(meta['first_byte'])
            <= timestamp(meta['last_byte']) <= timestamp(meta['updated']), 'capture_clock_mismatch')
    cap = capture_limit(folder, meta, follow, legacy)
    capture_size(meta, cap)
    if meta['state'] == 'disk-limit':
        free = meta.get('filesystem_free_bytes')
        require(cap == LOCAL_CAP and type(free) is int and 0 <= free <= LOCAL_FREE_RESERVE
                and meta['bytes'] < cap, 'invalid_disk_limit')
    rows = ReceiptRows(folder, meta, cap, follow, legacy)
    for _ in rows:
        pass
    first, last, updated = (timestamp(meta[k]) for k in ('first_byte', 'last_byte', 'updated'))
    integrity = 'legacy_no_reference_sha' if legacy else 'sha256_plr_local_ui_v1' if cap != CAP else 'sha256_plr_v1'
    info = dict(state=meta['state'], provisional=meta['state'] == 'receiving', bytes=meta['bytes'],
                integrity=integrity, local_ui_only=cap != CAP, byte_limit=cap, oversized_lines=rows.oversized,
                sha256=None if legacy else meta['sha256'], incomplete_tail_bytes=rows.partial,
                first_rx=first.isoformat(timespec='milliseconds'), last_rx=last.isoformat(timespec='milliseconds'),
                rx_span_s=round((last - first).total_seconds(), 3),
                last_rx_to_update_s=round((updated - last).total_seconds(), 3))
    if meta['state'] == 'disk-limit':
        info.update(filesystem_free_bytes=free, reserve_bytes=LOCAL_FREE_RESERVE)
    return rows, info


class Stats:
    """Keep exact endpoints for every sample. Drop rather than estimate a huge median."""
    def __init__(self):
        self.n = 0
        self.lo = self.hi = None
        self.values = []

    def add(self, v):
        self.lo = min(self.lo, v) if self.n else v
        self.hi = max(self.hi, v) if self.n else v
        self.n += 1
        if self.n <= 131072:
            self.values.append(v)

    def result(self):
        if not self.n:
            return None
        median = round(statistics.median(self.values), 4) if self.n == len(self.values) else None
        return dict(n=self.n, min=self.lo, median=median, max=self.hi)


class EventRange:
    def __init__(self):
        self.n = 0
        self.intervals = Stats()

    def add(self, row):
        stamp = row[0], row[2], row[3]
        if self.n:
            self.intervals.add(round((stamp[1] - self.last[1]) / 1e9, 3))
        else:
            self.first = stamp
        self.last = stamp
        self.n += 1

    def result(self, timed):
        if not self.n:
            return None
        out = dict(n=self.n, first_line=self.first[0], last_line=self.last[0])
        if timed:
            out.update(first_rx=self.first[2].isoformat(timespec='milliseconds'),
                       last_rx=self.last[2].isoformat(timespec='milliseconds'),
                       rx_interval_s=self.intervals.result())
        return out


def summarize(rows, timed, previous=None, consume=None, *, consume_row=None, timed_row=None):
    local_ui = isinstance(rows, ReceiptRows) and rows.cap != CAP
    counts, functions = Counter(), Counter()
    errno92_by_function, data_ranges = Counter(), {}
    trap, bus = EventRange(), EventRange()
    watchdog = {name: dict(n=0, first=None, last=None, unobserved_numbers=0, non_increasing=0) for name in UI}
    copies = {key: Stats() for key in ('prep_us', 'copy_us', 'total_us')}
    same = []
    clocks = apfs = last_submit = last_frame = first_line = None
    for row in rows:
        idx, line, _, _ = row
        if first_line is None:
            first_line = idx
        if consume is not None:
            consume(line)
        if timed_row is not None:
            timed_row(*row)
        if consume_row is not None:
            consume_row(idx, line, row[2])
        if m := FX.match(line):
            sec = float(m[1])
            clocks = [clocks[0] if clocks else sec, sec]
        # Raw user messages may quote kernel markers. Keep the producer's
        # timestamp, and pass the original bytes above to the local decoder.
        if not line or line.startswith(b'FXUI') or (local_ui and MESSAGE.search(line)):
            continue
        if m := COPY.match(line):
            sample = tuple(map(int, m.groups()))
            last_frame = max(last_frame or 0, sample[0])
            counts['a829'] += sample[4]
            for value, series in zip(sample[1:4], copies.values()):
                series.add(value)
            if sample[0] in MATCHED and len(same) <= len(MATCHED):
                same.append(sample)
        elif m := SUBMIT.match(line):
            last_submit = max(last_submit or 0, int(m[1]))
            counts['submit'] += 1
            counts['bb_submit'] += m[2] == b'backboardd'
        elif m := EXIT.match(line):
            proc, sig = m[1].decode('ascii'), int(m[2], 16) & 127
            counts[proc, 'exit'] += 1
            counts[proc, sig] += 1
            if proc == 'SpringBoard' and sig == 5:
                trap.add(row)
            if proc == 'backboardd' and sig == 10:
                bus.add(row)
        elif m := EXEC.match(line):
            counts[m[1].decode('ascii'), 'exec'] += 1
        elif m := CHECK.match(line):
            proc, current = m[1].decode('ascii'), int(m[2])
            updates = watchdog[proc]
            prior = updates['last'] if updates['n'] else (previous or {}).get(proc)
            if prior is not None:
                updates['unobserved_numbers'] += max(0, current - prior - 1)
                updates['non_increasing'] += int(current <= prior)
            if not updates['n']:
                updates['first'] = current
            updates['last'] = current
            updates['n'] += 1
        elif m := ERROR.match(line):
            counts[m[1].decode('ascii'), 'errors'] += 1
        elif m := APFS.match(line):
            apfs = [apfs[0] if apfs else idx, idx]
            function=m[1].decode('ascii')
            functions[function] += 1
            found92=bool(EILSEQ.search(line))
            full=bool(NO_SPACE.search(line))
            if found92: errno92_by_function[function]+=1
            counts['errno92']+=found92
            counts['enospc']+=full
            for name,present in (('errno92',found92),('enospc',full),('checksum',function=='obj_checksum_verify')):
                if present:
                    data_ranges.setdefault(name,[idx,idx])[1]=idx
        counts['gpu_errors'] += bool(re.match(rb'^ACE6T_GPU method=\d+ error=', line))
        counts['fallback'] += line.startswith(b'PLR A829 fallback')
        counts['gpu_role'] += b'setGPURole' in line and b'nil IOGPU' in line
        counts['touch'] += line.startswith(b'PLR touch lift=')
        counts['throttle'] += b'critical lines throttled' in line
        counts['no_space'] += b'no space left on device' in line.lower()
    require(first_line is not None, 'empty_capture')
    fixed = None
    if tuple(s[0] for s in same) == MATCHED:
        fixed = {}
        for pos, key in enumerate(copies, 1):
            series = Stats()
            for sample in same:
                series.add(sample[pos])
            fixed[key] = series.result()
    gpu = dict(global_submit_samples=counts['submit'], last_submit=last_submit,
               backboardd_submit_samples=counts['bb_submit'], method_error_lines=counts['gpu_errors'],
               a829_fallback_lines=counts['fallback'], nil_iogpu_role_lines=counts['gpu_role'],
               posted_last=last_frame, a829_copy_samples=counts['a829'],
               copy={k: v.result() for k, v in copies.items()}, f1_16_64_512=fixed)
    ui = {p: dict(exec_count=counts[p, 'exec'], exit_count=counts[p, 'exit'],
                  watchdog_success=watchdog[p], watchdog_errors=counts[p, 'errors']) for p in UI}
    return dict(lines=[first_line, idx], fxlog_s=clocks, gpu=gpu, ui=ui, springboard_sigabrt=counts['SpringBoard', 6],
                springboard_sigtrap=trap.result(timed), backboardd_sigbus=bus.result(timed),
                cameracaptured_sigsegv=counts['cameracaptured', 11], touch_lift_samples=counts['touch'],
                apfs=dict(lines=apfs, diagnostic_lines_by_function=dict(functions), explicit_errno92=counts['errno92'],
                          explicit_enospc=counts['enospc'],errno92_by_function=dict(errno92_by_function),
                          first_last_diagnostic_line=data_ranges),
                no_space_message_lines=counts['no_space'], fxlog_throttle_reports=counts['throttle'])


def fx_anchors(rows):
    for j, text, _, wall in rows:
        if m := FX.match(text):
            yield j, float(m[1]), wall


def split_replay(first, late):
    """Split only at a single large clock jump after a proven lagging replay.

    Quarantine the old anchor (possibly torn) and the lines up to a fresh
    anchor. A host pause alone is not evidence of replay. No inference if
    FXLOG restarted or post-gap anchors are misaligned or cover <10 seconds.
    """
    original = first.last_anchor if isinstance(first, ReceiptRows) else next(reversed(list(fx_anchors(first))), None)
    result = dict(classification='unresolved', replay=None, post_gap=None, gap=None)
    if not original:
        return result

    def lag(anchor):
        return (anchor[2] - original[2]).total_seconds() - (anchor[1] - original[1])

    gaps = 0
    aligned = True
    prev = left = right = None
    for anchor in fx_anchors(late):
        if anchor[1] < (prev or original)[1]:
            return result
        if prev and anchor[1] - prev[1] - (anchor[2] - prev[2]).total_seconds() >= 60:
            left, right = prev, anchor
            gaps += 1
        if gaps and abs(lag(anchor)) > 10:
            aligned = False
        prev = anchor
    if not prev:
        return result
    result['large_clock_jumps'] = gaps
    if gaps != 1:
        return result
    result['gap'] = dict(fxlog_s=[left[1], right[1]], fxlog_delta_s=round(right[1] - left[1], 3),
                         rx_delta_s=round((right[2] - left[2]).total_seconds(), 3),
                         uncertain_lines=[left[0], right[0] - 1], post_anchor_line=right[0])
    if left[0] <= 1 or lag(left) < 60 or prev[1] - right[1] < 10 or not aligned:
        return result
    result.update(classification='replay_then_clock_aligned_rx',
                  replay=summarize((r for r in late if r[0] < left[0]), False),
                  post_gap=summarize((r for r in late if r[0] >= right[0]), True))
    return result


def validate_follow(token, meta, extra):
    require(extra['continuation'] is True and extra['contiguous'] is False and extra['read_only'] is True
            and extra['prior_boot'] == token and extra.get('boot_id', token) == token
            and extra['prior_log_sha256'] == meta['sha256'] and extra['prior_last_byte'] == meta['last_byte']
            and timestamp(extra['started']) > timestamp(meta['last_byte']), 'continuation_mismatch')


def audit(token, continuation=None, legacy=False, *, consume=None, consume_row=None, timed_row=None):
    """Primary only. consume_row gets line number, bytes, and host RX monotonic ns.
    Keep consume(line) for existing readers. Discard results on any exception.
    """
    require(re.fullmatch('[0-9a-f]{16}', token), 'invalid_boot_id')
    require(not legacy or token == LEGACY and continuation is None, 'legacy_not_allowed')
    folder = WORK / 'full74/out' / token
    meta = metadata(folder, 'xnu-usb.json')
    record = metadata(folder, 'boot-result.json')
    image = validate_primary(folder, token, meta, report=record)
    first, info = load_capture(folder, meta, legacy=legacy)
    alarm = validate_outcome(record, first)
    info['outcome'] = record['outcome']
    if alarm:
        info['verified_panic_offsets'] = alarm
    summary = summarize(first, True, consume=consume, consume_row=consume_row, timed_row=timed_row)
    require(record == metadata(folder, 'boot-result.json'), 'capture_changed')
    report = dict(boot=token, image_sha256=image, primary=dict(capture=info, observations=summary),
                  timing='host_rx_only', hardware_acceptance='unverified')
    if continuation is not None:
        follow = Path(continuation)
        extra = metadata(follow, 'xnu-usb.json')
        validate_follow(token, meta, extra)
        tail, extra_info = load_capture(follow, extra, follow=True)
        prev = {k: summary['ui'][k]['watchdog_success']['last'] for k in UI}
        gap = (timestamp(extra['first_byte']) - timestamp(meta['last_byte'])).total_seconds()
        report['continuation'] = dict(capture=extra_info, contiguous=False, rx_gap_s=round(gap, 3),
                                      observations=summarize(tail, False, prev),
                                      windows=split_replay(first, tail))
    return report


class Parser(argparse.ArgumentParser):
    def error(self, message):
        raise Invalid('invalid_arguments')


def main(argv=None):
    parser = Parser(description=__doc__)
    parser.add_argument('boot', help='16 lower-case hex digits, no mutable selectors')
    parser.add_argument('--continuation', help='separate local capture directory under work/')
    parser.add_argument('--legacy-no-sha', action='store_true', help='allow the original R56+ baseline alone')
    try:
        args = parser.parse_args(argv)
        result = audit(args.boot, args.continuation, args.legacy_no_sha)
    except Invalid as exc:
        print(json.dumps(dict(error=str(exc))))
        return 2
    except (OSError, KeyError, TypeError, ValueError, OverflowError, AttributeError, RecursionError):
        print(json.dumps(dict(error='invalid_or_missing_artifact')))
        return 2
    print(json.dumps(result, indent=2, allow_nan=False))
    return 0


if __name__ == '__main__':
    sys.exit(main())
