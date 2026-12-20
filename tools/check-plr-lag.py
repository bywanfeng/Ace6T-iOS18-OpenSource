#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read a single R60 capture on the host. Never opens a device.

A delay reported here ends at software retirement, or at an observation of
pending input. No assumption is made about panel scanout or causality.
"""
import argparse
import bisect
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import re
import runpy
import stat
import sys

ROOT = Path(__file__).resolve().parents[1]
UI = runpy.run_path(str(ROOT/'tools/check-plr-ui.py'))
SESSION = UI['session']
SWIPE = runpy.run_path(str(ROOT/'tools/check-plr-swipe.py'))
PHYSICAL = runpy.run_path(str(ROOT/'tools/watch-ios-log.py'))['physical']
import bootresult
import plrlogprivacy as wire
import plrtrap
import plrui

MAX_TIME = (1 << 64) - 1
WINDOWS = 12
RANGE_LIMIT = 1024
METAL = UI['STAGES']
SLOTS = plrui.SLOTS
ROLES = plrui.NAMES[:5]
if not __debug__:
    raise SystemExit('Enable Python assertions')


def bounds(row, percent):
    """Nearest rank from the cumulative population, never from sparse windows."""
    if not row['n']:
        return None
    rank = (row['n'] * percent + 99) // 100
    total = 0
    lo = 0
    for n, end in zip(row['bins'], (*SWIPE['BOUNDS'], None)):
        total += n
        if total >= rank:
            return [lo, min(end-1, row['peak_us']) if end else row['peak_us']]
        lo = end
    raise ValueError('inconsistent bins')


class Intervals:
    """Merge clipped intervals, including late and overlapping evidence."""
    def __init__(self):
        self.ranges = []
        self.omitted = 0
        self.count = 0

    def add(self, a, b):
        if b <= a:
            return
        self.count += 1
        rows = self.ranges
        i = bisect.bisect_left(rows, (a,))
        if i and rows[i-1][1] >= a:
            i -= 1
        j = i
        while j < len(rows) and rows[j][0] <= b:
            a = min(a, rows[j][0])
            b = max(b, rows[j][1])
            j += 1
        if i == j and len(rows) >= RANGE_LIMIT:
            self.omitted += 1
            return
        rows[i:j] = [(a, b)]

    def report(self):
        return dict(observed_union_us=sum(b-a for a,b in self.ranges),
                    records=self.count, omitted=self.omitted)


class Selection:
    """Pass 1 keeps one time range per input. A pending sample can later close."""
    def __init__(self):
        self.windows = {}
        self.counts = Counter()
        self.gaps = SWIPE['GapAccumulator']()

    def feed(self, line):
        if not line.startswith((b'PLR gap ', b'PLR gapstat ')):
            return
        metric = wire.ui_metric(line)
        if not metric:
            self.counts['bad_record'] += 1
            return
        kind, v = metric
        if kind == 'PLR gapstat v1':
            self.gaps.histogram(v)
            return
        k = v['kind']
        old = len(self.gaps.samples[k])
        self.gaps.event(v)
        if old == len(self.gaps.samples[k]) or k == 0:
            return
        start, hid = v['input_us'], v['hid']
        if not v['age_us']:
            return
        end = start + v['age_us']
        key = start, hid
        prior = self.windows.get(key)
        self.counts['pending' if k == 3 else 'retired'] += 1
        if prior:
            if prior['phase'] != v['phase']:
                self.counts['conflicting_input'] += 1
                return
            if not prior['pending']:
                if end > prior['end_us'] or (k != 3 and end != prior['end_us']):
                    self.counts['conflicting_end'] += 1
                return
            if end < prior['end_us']:
                if k != 3:
                    self.counts['conflicting_end'] += 1
                return
        self.windows[key] = dict(input_us=start, end_us=end, elapsed_us=end-start, hid=hid,
                                 phase=v['phase'], pending=k == 3, frame=v['f'],
                                 source=('idle','contact','motion','pending')[k])
        if len(self.windows) > WINDOWS:
            drop = min(self.windows, key=lambda x:(self.windows[x]['elapsed_us'], x))
            del self.windows[drop]

    def summary(self, prefix_cut=False):
        hist = self.gaps.summary()['cumulative']
        if prefix_cut:
            # Earlier snapshots lie outside this view and may never have been read.
            hist['missing_snapshots'] = None
        for row in hist['categories'].values():
            for pct in (50, 95, 99):
                row['p%d_range_us' % pct] = bounds(row, pct)
        counters = self.counts.copy()
        counters.update({k:self.gaps.count[k] for k in ('bad_gap','gap_cap_drops')})
        return dict(retirement_histogram=hist, sparse_reports=dict(counters))


def stack_info(v, catalog):
    pcs = [hex(a) for a in v['bt']]
    item = dict(pc=hex(v['pc']), lr=hex(v['lr']), addresses=pcs,
                cache_slide=hex(v['slide']), error=v['err'])
    if pcs and v['bt'][0] != v['pc']:
        item['unmatched_pc'] = True
    elif catalog:
        plrtrap.annotate(dict(first=[item],recent=[],pc_samples=[]), *catalog)
    return item


class Window:
    def __init__(self, row):
        self.row = row
        self.intervals = {}
        self.longest = {}
        self.swipe = None
        self.scheduler = {}

    def clipped(self, a, b):
        return max(a, self.row['input_us']), min(b, self.row['end_us'])

    def event(self, a, b, group, details):
        lo, hi = self.clipped(a, b)
        if lo >= hi:
            return
        for name in ('any_sample',group):
            self.intervals.setdefault(name, Intervals()).add(lo, hi)
        prev = self.longest.get(group)
        if not prev or ((hi-lo, details.get('complete',False), a) >
                        (prev['overlap_us'], prev.get('complete',False), prev['begin_us'])):
            self.longest[group] = dict(begin_us=a, end_us=b, overlap_us=hi-lo, **details)

    def frame(self, v):
        if self.row['pending'] or self.row['frame'] != v['f'] or self.row['end_us'] != v['retire_us']:
            return
        a, b, c, d = (v[k] for k in ('valid_us','start_us','post_us','retire_us'))
        if not 0 < a <= b <= c <= d or not v['n']:
            return
        self.swipe = dict(valid_us=a, valid_to_start_us=b-a, start_to_post_us=c-b, post_to_retire_us=d-c,
                          input_to_validation_us=a-self.row['input_us'] if a >= self.row['input_us'] else None,
                          input_during_inflight=self.row['input_us'] > a,
                          sampled_hid=v['hid'], same_input=self.row['hid']==v['hid'] and
                          self.row['input_us']==v['hid_us'])

    def schedule(self, v):
        if v['pre'] or not 0 < v['span'] <= v['ms'] or v['ms'] > MAX_TIME//1000:
            return
        a, b = self.clipped(1000*(v['ms']-v['span']), 1000*v['ms'])
        if a >= b:
            return
        slot = SLOTS[v['slot']]
        prev = self.scheduler.get(slot)
        if not prev or v['rq'] > prev['rq']:
            self.scheduler[slot] = v

    def report(self):
        return dict(**self.row, intervals={k:v.report() for k,v in self.intervals.items()},
                    largest_overlaps=self.longest, matching_retirement=self.swipe,
                    scheduler_max_rq_samples=self.scheduler)


class Join:
    """Pass 2 joins evidence by device uptime, independent of host packet order."""
    def __init__(self, selection, catalog=None):
        self.windows = sorted([Window(v) for v in selection.windows.values()],
                              key=lambda w:w.row['elapsed_us'], reverse=True)
        self.catalog = catalog
        self.decoder = plrui.Messages()
        self.counters = Counter()
        self.edge = {}
        self.epoch = 0
        self.longest_callback_delay = None

    def interval(self, a, duration, name, **info):
        b = a + duration
        if a <= 0 or b > MAX_TIME:
            self.counters['bad_clock'] += 1
            return
        for window in self.windows:
            window.event(a, b, name, info)

    def feed(self, line):
        if line.startswith(b'FXLOG local stream open'):
            self.decoder.restart()
            self.epoch += 1
            return
        if line.startswith(b'QCOM USB LOSS') or line.startswith(b'PLR110  XNU arm_init'):
            self.edge.clear()
            self.decoder.drop()
            self.counters['discontinuity_notices'] += 1
            return
        if line.startswith(b'FXUI '):
            m = self.decoder.feed(line)
            if not m or not m['formatted'] or m['source_id'] not in range(1, 6):
                return
            # Only the frontend emits these timing records. Never interpret
            # quoted waits, crashes or display records in a user message.
            if m.get('event_type') not in (0x400,0x480) or not m['text'].startswith('PLR gputime v1 '):
                return
            if len(m['text']) > 254:
                self.counters['invalid_metal'] += 1
                return
            metric = wire.ui_metric(m['text'].encode('utf-8','surrogateescape'))
            if not metric or metric[0] != 'PLR gputime v1':
                self.counters['invalid_metal'] += 1
                return
            v = metric[1]
            delay = m['callback_us']-v['us']-v['duration_us']
            if delay < 0 or not v['n'] or m['pid'] <= 0:
                self.counters['metal_clock_or_identity_mismatch'] += 1
                return
            self.longest_callback_delay = max(self.longest_callback_delay or 0, delay)
            self.interval(v['us'],v['duration_us'],'Metal.'+ROLES[m['source_id']-1],
                          pid=m['pid'], tid=m['thread_id'], stage=METAL[v['stage']], n=v['n'],
                          callback_after_return_us=delay)
            return
        if not line.startswith((b'PLR gpuwait ', b'PLR ramio ', b'PLR swipe ', b'PLR uilag ',
                               b'PLR uiedge ', b'PLR uiwait ', b'PLR uistall ', b'PLR uiwaitloss ')):
            return
        parsed = wire.ui_metric(line)
        if not parsed:
            self.counters['invalid_metric'] += 1
            return
        tag, v = parsed
        if tag == 'PLR ramio v1':
            self.interval(v['us'],v['gate_us']+v['work_us'],'Data.'+('read','write','unmap')[v['op']],
                          gate_us=v['gate_us'], rc=v['rc'], blocks=v['blocks'])
        elif tag == 'PLR gpuwait v1':
            s = 'submit' if v['stage']==3 else 'fence'
            self.interval(v['us'],v['gate_us']+v['call_us'],'GPU.'+ROLES[v['role']-1]+'.'+s,
                          gate_us=v['gate_us'], hid=v['hid'], fence=v['fence'], rc=v['rc'])
        elif tag == 'PLR uilag v1':
            for window in self.windows:
                window.schedule(v)
        elif tag == 'PLR swipe v1':
            for window in self.windows:
                window.frame(v)
        elif tag == 'PLR uiwaitloss v1':
            self.edge.pop(v['slot'],None)
            self.counters['lost_waits'] += v['lost']
        elif tag == 'PLR uiedge v1':
            self.edge[v['slot']] = v
            self.interval(v['us'],v['wait_us'],'IPC.'+SLOTS[v['slot']],complete=v['phase']!=1,
                          kind=v['kind'],pid=v['pid'],tid=v['tid'],peer_pid=v['peer'] or None,phase=v['phase'])
        elif tag in ('PLR uiwait v1','PLR uistall v1'):
            slot = v['slot']
            e = self.edge.pop(slot,None)
            pending = tag == 'PLR uistall v1'
            if (not e or (e['phase']==1)!=pending or
                    any(v[k]!=e[k] for k in ('us','kind','wait_us'))):
                self.counters['stack_without_matching_edge'] += 1
                return
            for w in self.windows:
                top = w.longest.get('IPC.'+SLOTS[slot])
                if top and (top['begin_us'], top['end_us'], top['phase'], top['tid'], top['pid']) == (
                    e['us'], e['us']+e['wait_us'], e['phase'], e['tid'], e['pid']):
                    top['stack'] = stack_info(v,self.catalog)

    def summary(self):
        self.decoder.drop()
        return dict(windows=[w.report() for w in self.windows], events=dict(self.counters),
                    decoder=dict(self.decoder.count), max_metal_callback_after_return_us=self.longest_callback_delay,
                    stream_open_markers=self.epoch,
                    scope='selected HID observations to software retirement or pending lower bounds; '
                          'overlap is not attribution. Samples may be sparse, concurrent or missing. '
                          'Do not sum groups or turn selected examples into a frame rate.')


def read_interval(fd, start, end, consume):
    """Read exactly [start,end), skipping boundary fragments without concatenation."""
    digest = hashlib.sha256()
    size = end - start
    if start:
        fd.seek(start - 1)
        partial = fd.read(1) != b'\n'
    else:
        fd.seek(0)
        partial = False

    def blocks():
        left = size
        while left:
            block = fd.read(min(left, 1 << 18))
            if not block:
                raise ValueError('capture shortened')
            digest.update(block)
            left -= len(block)
            yield block
    for line, damaged in PHYSICAL(blocks(), require_newline=True):
        if not damaged and not partial:
            consume(line)
        partial = False
    return digest.hexdigest()


def disk_usage(folder, meta):
    """Live view/index expansion is separate from the raw byte limit."""
    files = {}
    for name in ('xnu.log', 'xnu-rx.jsonl', 'live.log'):
        try:
            item = (folder/name).lstat()
            if stat.S_ISREG(item.st_mode):
                files[name] = item.st_size
        except FileNotFoundError:
            pass
    fs = os.statvfs(folder)
    headroom = max(0, fs.f_bavail*fs.f_frsize-SESSION['LOCAL_FREE_RESERVE'])
    raw = files.get('xnu.log',0)
    ratio = sum(files.values())/raw if raw else None
    rate = meta.get('ui_health',{}).get('recent_bytes_s',0)
    estimate = int(headroom/(ratio*rate)) if ratio and rate>0 and raw>=1024*1024 else None
    return dict(bytes_on_host=files, available_above_reserve=headroom,
                size_ratio=round(ratio,3) if ratio else None,
                rough_disk_seconds_at_observed_ratio=estimate)


def read_capture(folder, live, mib=16):
    token = folder.name
    require = SESSION['require']
    meta = SESSION['metadata'](folder,'xnu-usb.json')
    require(meta.get('privacy')==SESSION['LOCAL_PROFILE'] and meta.get('redacted_lines')==0,
            'expected_local_raw')
    snapshot = UI['monitor'](folder,meta)
    size = snapshot['bytes_indexed']
    start = max(0,size-(mib<<20)) if live else 0
    selected = Selection()
    try:
        catalog = bootresult.cache_catalog()
    except (OSError, KeyError, ValueError, TypeError):
        catalog = None
    path = folder/'xnu.log'
    # The file can grow while reading the pinned prefix. Never follow rotation.
    with os.fdopen(os.open(path,os.O_RDONLY|os.O_NOFOLLOW|os.O_NONBLOCK),'rb') as src:
        st = os.fstat(src.fileno())
        require(stat.S_ISREG(st.st_mode) and st.st_size >= size, 'missing_capture')
        if live:
            expected = read_interval(src,start,size,selected.feed)
        else:
            proof = SESSION['audit'](token,consume=selected.feed)
            require(proof['image_sha256']==snapshot['image_expected'] and
                    SESSION['metadata'](folder,'xnu-usb.json')==meta, 'capture_changed')
            expected = meta['sha256']
        joined = Join(selected,catalog)
        actual = read_interval(src,start,size,joined.feed)
        now = path.lstat()
        require((now.st_dev,now.st_ino)==(st.st_dev,st.st_ino) and now.st_size >= size and
                (live or now.st_size==size) and expected==actual, 'unstable_log_window')
    report = dict(boot=token, image_sha256=snapshot['image_expected'], state=snapshot['state'],
                  provisional=live, verified_receipt=not live, bytes_examined=[start,size],
                  observed_file_sha256=actual if not start else None, disk=disk_usage(folder,meta),
                  collector_warnings=snapshot['warnings'], hardware_acceptance='unverified',
                  text_index='22G100_cache_candidates' if catalog else 'unavailable')
    report.update(selected.summary(bool(start)))
    report.update(joined.summary())
    return report


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('boot', help='exact R60 boot ID')
    cli.add_argument('--live',action='store_true',help='provisional, recent complete rows only')
    cli.add_argument('--tail-mib',type=int,help='live read size (1 to 256 MiB, default 16)')
    a = cli.parse_args()
    if not re.fullmatch('[0-9a-f]{16}',a.boot):
        cli.error('exact BOOT_ID required')
    if a.tail_mib is not None and not (a.live and 1 <= a.tail_mib <= 256):
        cli.error('--tail-mib needs --live and a value in [1,256]')
    try:
        result = read_capture(ROOT/'work/full74/out'/a.boot,a.live,a.tail_mib or 16)
    except (SESSION['Invalid'], OSError, ValueError, TypeError, KeyError, OverflowError) as exc:
        raise SystemExit('Cannot verify the requested capture: '+type(exc).__name__) from None
    print(json.dumps(result,sort_keys=True,indent=2,allow_nan=False))


if __name__ == '__main__':
    main()
