#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline R60 swipe timing. Only validated, numeric PLR metrics enter the aggregates.

The successful HID submission preceding validation is a temporal neighbour.
The presenter observes a software queue completion, never physical scanout.
Only the primary capture is included. Results cannot establish an FPS or a
population-wide slow-frame percentage from the sparse trigger windows.
"""
from array import array
from bisect import bisect_right
from collections import Counter, deque, namedtuple
import json
from pathlib import Path
import runpy
import sys

ROOT = Path(__file__).resolve().parents[1]
metric = runpy.run_path(str(ROOT/'work/full74/plrlogprivacy.py'))['ui_metric']
SWIPE = 'PLR swipe v1'
GPU = 'PLR gpuwait v1'
GAP = 'PLR gap v1'
GAPSTAT = 'PLR gapstat v1'
BOUNDS = (16667, 33334, 50000, 100000, 500000, 1000000, 5000000)
BINS = ('lt17', 'lt34', 'lt50', 'lt100', 'lt500', 'lt1000', 'lt5000', 'ge5000')
KINDS = ('no_input', 'contact_edges_only', 'includes_move')
Frame = namedtuple('Frame', 'n f hid phase hid_us valid_us start_us post_us retire_us mode')
MAX_SAMPLES = 65536
MAX64 = (1 << 64) - 1


def percentiles(values):
    """Use the same sorted index convention as sheng-latency-report."""
    data = sorted(values)
    if not data:
        return dict(n=0)
    out = dict(n=len(data), min=data[0], max=data[-1])
    for p in (50, 90, 95, 99):
        out['p'+str(p)] = data[len(data)*p//100]
    return out


class GapAccumulator:
    """Cumulative interval histogram and sparse long-delay examples are independent."""
    def __init__(self):
        self.last = self.current = 0
        self.pending = {}
        self.complete = {}
        self.count = Counter()
        self.samples = [array('Q') for _ in range(4)]
        self.ages = [array('Q') for _ in range(4)]
        self.waiting = None

    def histogram(self, v):
        number, kind = v['sample'], v['kind']
        bins = tuple(v[k] for k in BINS)
        total, peak = v['total'], v['peak_us']
        highest = max((i for i,n in enumerate(bins) if n), default=None)
        prior = self.complete.get(kind)
        if (not number or sum(bins) != total or (not total and peak) or
                total and bisect_right(BOUNDS,peak) != highest or
                prior and (peak < prior[1] or any(a < b for a,b in zip(bins,prior[0])))):
            self.count['bad_stat'] += 1
            return
        if number < self.current or number <= self.last or number == self.current and kind in self.pending:
            self.count['bad_stat'] += 1
            return
        if number != self.current:
            self.count['incomplete'] += bool(self.pending)
            self.count['missing'] += number-self.current-1
            self.current = number
            self.pending = {}
        self.pending[kind] = bins, peak
        if len(self.pending) == 3:
            self.complete = self.pending
            self.last = number
            self.pending = {}

    def event(self, v):
        kind, frame, hid, phase = v['kind'], v['f'], v['hid'], v['phase']
        contact, retire, gap, age = v['input_us'], v['retire_us'], v['gap_us'], v['age_us']
        if kind == 3:
            valid = (hid and phase and contact and age >= 100000 and contact+age <= MAX64 and
                     (frame and 0 < retire <= contact and gap == contact+age-retire or
                      not frame and not retire and not gap))
        else:
            valid = (frame and 100000 <= gap <= retire and
                     ((not kind and not (contact or age or phase or hid)) or
                      (kind and hid and phase and contact and contact+age == retire and age <= gap)))
        if not valid:
            self.count['bad_gap'] += 1
            return
        if len(self.samples[kind]) >= MAX_SAMPLES:
            self.count['gap_cap_drops'] += 1
            return
        if kind == 3:
            if self.waiting != (frame, hid):
                self.count['episodes'] += 1
                self.waiting = frame, hid
        self.samples[kind].append(gap)
        if kind:
            self.ages[kind].append(age)

    def summary(self):
        categories = {}
        for kind, (bins, peak) in self.complete.items():
            categories[KINDS[kind]] = dict(n=sum(bins), bins=bins, peak_us=peak,
                                          ge_100ms=sum(bins[4:]), ge_1s=sum(bins[6:]))
        return dict(
            cumulative=dict(scope='all_adjacent_software_retirements_through_last_complete_snapshot',
                            snapshot=self.last or None, upper_bounds_exclusive_us=BOUNDS,
                            categories=categories, invalid=self.count['bad_stat'],
                            partial_snapshots=self.count['incomplete']+bool(self.pending),
                            missing_snapshots=self.count['missing']),
            sparse=dict(scope='throttled_examples_only', invalid=self.count['bad_gap'],
                        cap_drops=self.count['gap_cap_drops'],
                        interval_us={k:percentiles(self.samples[i]) for i,k in enumerate(KINDS)},
                        input_to_retire_us={k:percentiles(self.ages[i]) for i,k in enumerate(KINDS) if i},
                        pending_episodes=self.count['episodes'],
                        pending_age_lower_bound_us=percentiles(self.ages[3])))


class SwipeAccumulator:
    """Call feed(line: bytes) or add(*ui_metric(line)) for one boot.

    Keep the sparse frames and a bounded set of candidate submit intervals.
    A declared cap is preferable to extrapolating a silently truncated tail.
    """
    def __init__(self):
        self.rows = []
        self.latest = deque(maxlen=8)
        self.submits = {}
        self.count = Counter()
        self.cut = False
        self.last_hid = None
        self.gaps = GapAccumulator()

    def feed(self, line):
        if not line.startswith((b'PLR swipe ', b'PLR gpuwait ', b'PLR gap ', b'PLR gapstat ')):
            return
        parsed = metric(line.rstrip(b'\r\n'))
        if parsed:
            self.add(*parsed)
        elif line.startswith(b'PLR swipe '):
            self.count['invalid_swipe'] += 1
            self.cut = True
        elif line.startswith(b'PLR gap'):
            self.gaps.count['bad_stat' if line.startswith(b'PLR gapstat ') else 'bad_gap'] += 1
        else:
            self.count['invalid_gpu'] += 1

    def add(self, prefix, values):
        """Accept only the exact pre-validated (prefix, values) from ui_metric."""
        if prefix == GAP:
            self.gaps.event(values)
            return
        if prefix == GAPSTAT:
            self.gaps.histogram(values)
            return
        if prefix == GPU:
            # Compositor Submit only. Its HID number was read at call return,
            # so include it only after checking both ends against HID/validation.
            if values['role'] != 1 or values['stage'] != 3 or values['rc'] or not values['hid']:
                return
            start = values['us']
            end = start + values['gate_us'] + values['call_us']
            if not start or end > MAX64:
                self.count['invalid_gpu'] += 1
            elif self.count['submits'] >= MAX_SAMPLES:
                self.count['gpu_cap_drops'] += 1
            else:
                self.count['submits'] += 1
                self.submits.setdefault(values['hid'], []).append((start, end))
            return
        if prefix != SWIPE:
            return
        r = Frame(*(values[k] for k in Frame._fields))
        self.count['observed'] += 1
        has_hid = r.hid and r.phase and 0 < r.hid_us <= r.valid_us
        empty = not (r.hid or r.phase or r.hid_us) and r.mode in (1, 3)
        if not (r.n and r.f and 0 < r.valid_us <= r.start_us <= r.post_us <= r.retire_us
                and (has_hid or empty)):
            self.count['invalid_swipe'] += 1
            self.cut = True
            return
        # A control sample can be emitted again as pre-trigger context.
        if any(r[:-1] == prev[:-1] for prev in self.latest):
            self.count['repeat'] += 1
            return
        if self.latest:
            prev = self.latest[-1]
            if r.f <= prev.f or r.n <= prev.n or r.retire_us < prev.retire_us:
                self.count['out_of_order'] += 1
                self.cut = True
                return
            # The driver retains an older-than-500ms contact only if it
            # arrived after the previous software retirement.
            if (r.f == prev.f+1 and r.hid and r.valid_us-r.hid_us > 500000
                    and r.hid_us < prev.retire_us):
                self.count['invalid_swipe'] += 1
                self.cut = True
                return
        if r.hid and self.last_hid:
            prior = self.last_hid
            if (r.hid < prior.hid or r.hid_us < prior.hid_us or
                    r.hid == prior.hid and (r.hid_us != prior.hid_us or r.phase != prior.phase)):
                self.count['invalid_swipe'] += 1
                self.cut = True
                return
        if len(self.rows) >= MAX_SAMPLES:
            self.count['frame_cap_drops'] += 1
            return
        if r.hid:
            self.last_hid = r
        self.rows.append((r, self.cut))
        self.latest.append(r)
        self.cut = False

    def summary(self):
        names = ('hid_to_valid', 'hid_to_start', 'hid_to_post', 'hid_to_retire',
                 'hid_to_gpu_start', 'gpu_call_with_gate', 'gpu_end_to_valid', 'gpu_end_to_retire',
                 'valid_to_start', 'start_to_post', 'post_to_retire', 'valid_to_retire',
                 'retire_interval', 'active_retire_interval', 'hid_adjacent_interval',
                 'continuous_move_retire_interval')
        series = {key: array('Q') for key in names}
        counts = self.count.copy()
        modes = [0]*4
        phases = [0]*4
        longest = streak = 0
        prev = None
        last_hid = 0
        for row, cut in self.rows:
            modes[row.mode] += 1
            phases[row.phase] += 1
            series['valid_to_start'].append(row.start_us-row.valid_us)
            series['start_to_post'].append(row.post_us-row.start_us)
            series['post_to_retire'].append(row.retire_us-row.post_us)
            series['valid_to_retire'].append(row.retire_us-row.valid_us)
            if row.hid and row.hid != last_hid:
                last_hid = row.hid
                for field in ('valid', 'start', 'post', 'retire'):
                    series['hid_to_'+field].append(getattr(row,field+'_us')-row.hid_us)
                candidates = [(b, a) for a,b in self.submits.get(row.hid, ())
                              if row.hid_us <= a <= b <= row.valid_us]
                if candidates:
                    end, start = max(candidates)
                    counts['multiple_candidates'] += len(candidates)>1
                    series['hid_to_gpu_start'].append(start-row.hid_us)
                    series['gpu_call_with_gate'].append(end-start)
                    series['gpu_end_to_valid'].append(row.valid_us-end)
                    series['gpu_end_to_retire'].append(row.retire_us-end)
            adjacent = prev is not None and not cut and row.f == prev.f+1 and row.n == prev.n+1
            long_gap = False
            if adjacent:
                delta = row.retire_us-prev.retire_us
                series['retire_interval'].append(delta)
                long_gap = bool(row.hid and (prev.hid or row.hid_us >= prev.retire_us)
                                and prev.hid != row.hid and delta >= 33334)
                new_touch = row.phase in (1, 2) and row.hid != prev.hid and prev.retire_us <= row.hid_us
                if new_touch:
                    series['active_retire_interval'].append(delta)
                    counts['active_ge_100ms'] += delta >= 100000
                if prev.hid and row.hid == prev.hid+1:
                    hid_delta = row.hid_us-prev.hid_us
                    series['hid_adjacent_interval'].append(hid_delta)
                    if (new_touch and prev.phase in (1, 2) and row.phase == 2 and
                            max(hid_delta, row.hid_us-prev.retire_us, row.retire_us-row.hid_us) <= 16700):
                        series['continuous_move_retire_interval'].append(delta)
            else:
                streak = 0
                counts['discontinuities'] += prev is not None
            copy_slow = row.post_us-row.start_us >= 16667
            queue_slow = row.retire_us-row.valid_us >= 33334
            if row.hid and (copy_slow or queue_slow or long_gap):
                counts['copy_slow'] += copy_slow
                counts['queue_slow'] += queue_slow
                counts['gap_slow'] += long_gap
                counts['slow'] += 1
                counts['slow_runs'] += not streak
                streak += 1
                longest = max(streak,longest)
            else:
                streak = 0
            prev = row
        return dict(
            scope='sparse_temporal_neighbours_only', timebase='mach_absolute_time_us',
            panel_scanout_measured=False, causal_pairing=False, continuous_capture_assumed=False,
            sampled=dict(observed=counts['observed'], unique=len(self.rows), repeated=counts['repeat'],
                         invalid=counts['invalid_swipe'], out_of_order=counts['out_of_order'],
                         discontinuities=counts['discontinuities'], cap_drops=counts['frame_cap_drops'],
                         modes=dict(zip(('control','before','trigger','after'),modes)),
                         phases=dict(zip(('none','begin','update','end'),phases))),
            hid_scope='first_observed_frame_per_distinct_hid_no_later_than_validation',
            submit_scope='nearest_successful_compositor_submit_same_hid_between_hid_and_validation',
            submit_candidates=dict(observed=counts['submits'], matched=len(series['hid_to_gpu_start']),
                                   ambiguous=counts['multiple_candidates'], invalid=counts['invalid_gpu'],
                                   cap_drops=counts['gpu_cap_drops']),
            intervals_scope='consecutive_attempt_and_software_frame_numbers_only',
            slow=dict(observed=counts['slow'], segments=counts['slow_runs'], longest_frames=longest,
                      copy_ge_16667us=counts['copy_slow'], validation_to_retire_ge_33334us=counts['queue_slow'],
                      changed_hid_gap_ge_33334us=counts['gap_slow'], active_gap_ge_100ms=counts['active_ge_100ms']),
            retire_gaps=self.gaps.summary(),
            us={key:percentiles(vals) for key,vals in series.items()})


def main(argv=None):
    session = runpy.run_path(str(ROOT/'tools/check-plr-session.py'))
    parser = session['Parser'](description=__doc__)
    parser.add_argument('boot', help='local 16-character primary capture ID')
    try:
        args = parser.parse_args(argv)
        acc = SwipeAccumulator()
        result = session['audit'](args.boot, consume=acc.feed)
        report = dict(boot=result['boot'], image_sha256=result['image_sha256'],
                      capture=result['primary']['capture'], swipe=acc.summary())
    except session['Invalid'] as exc:
        print(json.dumps(dict(error=str(exc))))
        return 2
    except (OSError, KeyError, TypeError, ValueError, OverflowError, AttributeError, RecursionError):
        print(json.dumps(dict(error='invalid_or_missing_artifact')))
        return 2
    print(json.dumps(report,indent=2,allow_nan=False))
    return 0


if __name__ == '__main__':
    sys.exit(main())
