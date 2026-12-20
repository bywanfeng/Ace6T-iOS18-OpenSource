# SPDX-License-Identifier: BSD-2-Clause-Patent
"""R61 /private/var statfs and arrival order. No OS message text is parsed here."""
from collections import Counter, deque
import re

MAX64 = (1 << 64) - 1
MAX32 = (1 << 32) - 1
REASONS = ('ok', 'syscall', 'wrong_mount', 'mount_flags', 'geometry', 'clock_regressed')
PREFIX = (b'PLR fswatch ', b'PLR fsbegin ', b'PLR fsstat ')
FIELDS = {
    b'fswatch': 'us active',
    b'fsbegin': 'n us',
    b'fsstat': 'n us took_us reason error size blocks free avail',
}
NUMBER = re.compile(rb'0|[1-9][0-9]{0,19}')


def metric(line):
    if len(line) > 254 or not line.startswith(PREFIX):
        return None
    fields = line.split(b' ')
    if len(fields) < 4 or fields[2] != b'v1':
        return None
    kind = fields[1]
    keys = FIELDS[kind].split()
    if len(fields) != len(keys) + 3:
        return None
    v = {}
    for field, key in zip(fields[3:], keys):
        name, _, raw = field.partition(b'=')
        if name != key.encode() or not NUMBER.fullmatch(raw) or int(raw) > MAX64:
            return None
        v[key] = int(raw)
    if kind == b'fswatch':
        return (kind, v) if v['active'] <= 1 else None
    if not 0 < v['n'] <= MAX32:
        return None
    if kind == b'fsstat':
        size, blocks = v['size'], v['blocks']
        if (v['us'] + v['took_us'] > MAX64 or v['reason'] >= len(REASONS)
                or v['error'] > MAX32 or (v['reason'] != 1 and v['error'])):
            return None
        if v['reason']:
            if size or blocks or v['free'] or v['avail'] or (v['reason'] == 5 and v['took_us']):
                return None
        elif (not 512 <= size <= 65536 or size & (size - 1) or
              not 0 < blocks * size <= 2**31 or not v['avail'] <= v['free'] <= blocks):
            return None
    return kind, v


def check_profile(health, boot):
    """Compare the image's signed-addon checks with the on-wire record version.

    An older image without the flag should not trigger a missing sensor alarm.
    This is additive to the regular manifest/receipt checks.
    """
    checks = boot.get('payload', {}).get('gpuaddon_checks', {})
    profile = checks.get('data_space_v1')
    observed = health.get('device_observations', {}).get('data_space', {})
    declared = 'data_space_v1' in checks
    if declared and (type(profile) is not bool or profile is not checks.get('local_ui')):
        return 'data_space_profile_mismatch'
    if observed.get('watchers') and profile is not True:
        return 'data_space_unexpected_version'
    if profile is True:
        if observed.get('decoder_version') != 1:
            return 'data_space_decoder_missing'
        if not observed.get('watchers') or not observed.get('watch'):
            return 'data_space_watch_missing'
    return None


class SpaceMonitor:
    """Small current state for live progress. Only the final reader retains series."""
    def __init__(self):
        self.watchers = self.n = self.order = self.peak_us = 0
        self.watch = self.pending = self.latest = self.last_good = None
        self.last_us = self.origin_ns = None
        self.idx = self.tick = None
        self.gaps, self.outcomes = Counter(), Counter()
        self.counts, self.first, self.last = Counter(), {}, {}
        self.exits_before = {}
        self.min_avail = None
        self.history = None

    def keep_series(self):
        self.history = {'samples': deque(maxlen=1023), 'springboard': deque(maxlen=127)}

    def receipt(self, idx, tick):
        # ReceiptRows timestamps the host read completing this line. Never
        # subtract these ticks from a device uptime or an FXUI callback clock.
        if self.origin_ns is None:
            self.origin_ns = tick
        self.idx, self.tick = idx, tick

    def note(self, kind, **details):
        self.order += 1
        row = dict(kind=kind, order=self.order, **details)
        if self.origin_ns is not None:
            row.update(line=self.idx, rx_us=(self.tick-self.origin_ns)//1000)
        if kind == 'sb_exec' and 'sb_exit' in self.last:
            prior = self.last['sb_exit']
            if prior['order'] > self.last.get('sb_exec', {}).get('order', 0):
                row['preceding_exit_order'] = prior['order']
                if 'rx_us' in row and 'rx_us' in prior:
                    row['after_exit_rx_us'] = row['rx_us']-prior['rx_us']
        self.counts[kind] += 1
        if kind not in self.first:
            self.first[kind] = row
            if kind in ('errno92', 'enospc', 'low_space', 'checksum'):
                self.exits_before[kind] = self.counts['sb_exit']
        self.last[kind] = row
        if self.history is not None and kind in ('sb_exit', 'sb_exec', 'sample'):
            key = 'samples' if kind == 'sample' else 'springboard'
            self.history.setdefault(key + '_first', row)
            if self.history[key + '_first'] is not row:
                self.history[key].append(row)
        return row

    def restart(self):
        if self.pending:
            self.gaps['abandoned'] += 1
        self.pending = self.watch = self.latest = self.last_good = None
        self.n = 0

    def feed(self, line):
        parsed = metric(line)
        if not parsed:
            self.gaps['invalid_or_wrong_version'] += 1
            return
        kind, v = parsed
        start = v['us']
        if self.last_us is not None and start < self.last_us:
            self.gaps['time_regression'] += 1
            return
        if kind == b'fswatch':
            if self.watch:
                self.gaps['unmarked_restart'] += 1
                self.restart()
            self.watchers += 1
            self.watch = v
            self.last_us = start
            return
        if not self.watch or not self.watch['active']:
            self.gaps['no_active_watcher'] += 1
            return
        if kind == b'fsbegin':
            if v['n'] <= self.n:
                self.gaps['sequence_regression'] += 1
                return
            if self.pending:
                self.gaps['missing_end'] += 1
            if v['n'] > self.n + 1:
                self.gaps['missing_begin'] += v['n'] - self.n - 1
            self.n, self.last_us, self.pending = v['n'], start, v
            return
        if not self.pending or (v['n'], start) != (self.pending['n'], self.pending['us']):
            self.gaps['unmatched_end'] += 1
            return
        self.pending = None
        self.last_us = start + v['took_us']
        self.peak_us = max(self.peak_us, v['took_us'])
        reason = REASONS[v['reason']]
        self.outcomes[reason] += 1
        record = dict(epoch=self.watchers, n=v['n'], us=start, took_us=v['took_us'],
                      reason=reason, error=v['error'])
        if not v['reason']:
            size, blocks, free, avail = (v[k] for k in ('size', 'blocks', 'free', 'avail'))
            pressure = 'critical' if 100*avail <= 2*blocks else 'low' if 10*avail <= blocks else 'normal'
            record.update(block_bytes=size, total_bytes=blocks*size, free_bytes=free*size,
                          avail_bytes=avail*size, used_bytes=(blocks-free)*size,
                          used_pct=round(100*(blocks-free)/blocks, 4),
                          avail_pct=round(100*avail/blocks, 4), pressure=pressure)
            prev = self.latest
            if (prev and prev['reason'] == 'ok' and prev['n'] + 1 == v['n']
                    and prev['block_bytes'] == size and prev['total_bytes'] == blocks*size):
                record.update(delta_avail_bytes=avail*size-prev['avail_bytes'],
                              delta_used_pp=round(100*(prev['free_bytes']-free*size)/(blocks*size), 4),
                              interval_us=start-prev['us'])
        self.latest = self.note('sample', **record)
        if reason == 'ok':
            self.last_good = self.latest
            if self.min_avail is None or self.latest['avail_bytes'] < self.min_avail['avail_bytes']:
                self.min_avail = self.latest
            if pressure != 'normal':
                self.note('low_space', epoch=self.watchers, n=v['n'], avail_bytes=avail*size)

    def report(self, device_us=0):
        warnings = []
        if self.gaps:
            warnings.append('data_space_incomplete')
        age = max(0, device_us-self.last_us) if self.last_us is not None and self.watch else None
        if self.watch and not self.watch['active']:
            warnings.append('data_space_unavailable')
        elif self.pending:
            if age >= 10_000_000:
                warnings.append('data_space_pending')
        elif self.watch and age >= 100_000_000:
            warnings.append('data_space_stale')
        elif self.watch and not self.n and age >= 10_000_000:
            # The first job is armed for five seconds after fswatch.
            # Queue creation alone does not show the worker ever started.
            warnings.append('data_space_not_started')
        if self.latest:
            if self.latest['reason'] != 'ok':
                warnings.append('data_space_failed')
            elif not self.pending and age < 100_000_000 and self.latest['pressure'] != 'normal':
                warnings.append('data_space_' + self.latest['pressure'])
        return dict(decoder_version=1, watchers=self.watchers, watch=self.watch, pending=self.pending,
                    has_valid_sample_in_epoch=self.last_good is not None,
                    last_record_age_us=age, latest=self.latest, last_valid_in_epoch=self.last_good,
                    minimum_available_sample=self.min_avail, max_statfs_us=self.peak_us,
                    outcomes=dict(self.outcomes), gaps=dict(self.gaps), warnings=warnings,
                    ordered_counts=dict(self.counts),
                    first=self.first.copy(), last=self.last.copy(),
                    exit_requests_around_first={k:dict(before=n, after=self.counts['sb_exit']-n)
                                                for k,n in self.exits_before.items()})

    def series(self):
        result = {}
        for key, total in (('samples', self.counts['sample']),
                           ('springboard', self.counts['sb_exit'] + self.counts['sb_exec'])):
            records = [self.history[key+'_first'], *self.history[key]] if total else []
            result[key] = dict(records=records, omitted=total-len(records))
        return result


def backing(watch, device_us):
    """The pinned Data driver limits resident pages independently of APFS."""
    if not watch or not watch['ok']:
        return None
    resident = watch['usedKiB'] * 1024
    cap = 1 << 30
    return dict(us=watch['us'], cap_bytes=cap, resident_bytes=resident,
                unused_budget_bytes=cap-resident, resident_pct=round(100*resident/cap, 4),
                high=10*resident >= 9*cap, stale=device_us-watch['us'] > 100_000_000)
