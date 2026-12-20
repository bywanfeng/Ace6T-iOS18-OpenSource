# SPDX-License-Identifier: BSD-2-Clause-Patent
"""One physical record at a time. No FXUI decoding or lifecycle inference across gaps.

The sampled n is a kernel counter, not a count of captured exits. The kernel
prints the first 16 and every fourth thereafter. A same-PID pair in a stream
is evidence of ordering only, not proof of identity or causation.
"""
from bisect import bisect_right
from collections import Counter, deque
from copy import deepcopy
import re

_TRAP = re.compile(
    rb'PLR SB trap n=([1-9][0-9]{0,9}) pid=([1-9][0-9]{0,5}) pc=([0-9a-f]{1,12}) '
    rb'lr=([0-9a-f]{1,12}) base=([0-9a-f]{1,12}) cacheSlide=([0-9a-f]{1,8}) '
    rb'frames=([0-4]) err=([0-9]{1,3}) trunc=([01]) bt=([0-9a-f]{1,12}(?:,[0-9a-f]{1,12}){3})')
_EXEC = re.compile(rb'PLR exec ([1-9][0-9]{0,5}) ([A-Za-z0-9_.-]{1,80})')
_EXIT = re.compile(rb'PLR exit request ([1-9][0-9]{0,5}) SpringBoard wait-status=([0-9a-f]{1,8})')
_LIMIT = 0x00007ffffe000000
_FIRST, _LAST, _KEYS = 4, 12, 64


def _decode(line):
    m = _TRAP.fullmatch(line)
    if not m:
        return None
    n, pid = int(m[1]), int(m[2])
    pc, lr, base, slide = (int(v,16) for v in m.groups()[2:6])
    count, err, trunc = map(int, m.groups()[6:9])
    trace = [int(v,16) for v in m[10].split(b',')]
    # backtrace_user starts with the saved-state PC. The 4-word vector is
    # zero-padded. A failed unwind can legitimately have a PC and no frames.
    if (n > 0xffffffff or (n > 16 and n % 4) or any(trace[count:]) or
        (count and (not all(trace[:count]) or trace[0] != pc)) or
        any(x and (x < 4096 or x >= _LIMIT or x % 4) for x in (pc,lr,base,*trace))):
        return None
    return dict(n=n, pid=pid, pc=hex(pc), lr=hex(lr), base=hex(base), cache_slide=hex(slide),
                frames=count, error=err, truncated=bool(trunc), addresses=[hex(t) for t in trace[:count]],
                stack=('no_pc' if not pc else 'pc_only' if count < 2 else
                       'partial' if err or trunc else 'bounded'))


class TrapObserver:
    """Track one stream; pass raw outer lines with or without terminal CRLF."""

    def __init__(self):
        self.samples = self.execs = self.exits = self.max_n = self.unindexed = 0
        self.first, self.recent = [], deque(maxlen=_LAST)
        self.pcs, self.joins, self.issues = Counter(), Counter(), Counter()
        self.active = self.pending = None
        self.last_n = 0

    def _gap(self):
        self.active = self.pending = None

    def feed(self, line, offset=None, damaged=False):
        if line is None:
            self._gap()
            self.last_n = 0
            return
        if not line.startswith((b'PLR ',b'QCOM USB LOSS',b'PLR110  XNU arm_init')):
            return
        if line.startswith((b'QCOM USB LOSS',b'PLR110  XNU arm_init')):
            self._gap()
            if line.startswith(b'PLR110'):
                self.last_n = 0
            return
        if not line.startswith((b'PLR SB trap',b'PLR exec ',b'PLR exit request ')):
            return
        if len(line) > 256 or damaged:
            if line.startswith(b'PLR SB trap'):
                self.issues['damaged'] += 1
            self._gap()
            return
        if line.endswith(b'\n'):
            line = line[:-1]
            if line.endswith(b'\r'):
                line = line[:-1]
        if line.startswith(b'PLR exec '):
            m = _EXEC.fullmatch(line)
            if not m:
                if b'SpringBoard' in line:
                    self._gap()
                return
            pid = int(m[1])
            if m[2] == b'SpringBoard':
                self.execs += 1
                self.pending = None
                self.active = (pid, self.execs, offset)
            elif ((self.active and self.active[0] == pid) or
                  (self.pending and self.pending[0] == pid)):
                self._gap()
            return
        if line.startswith(b'PLR exit request '):
            m = _EXIT.fullmatch(line)
            if not m:
                if b'SpringBoard' in line:
                    self._gap()
                return
            pid, status = int(m[1]), int(m[2],16)
            origin = self.active if self.active and self.active[0] == pid else None
            duplicate = bool(self.pending and self.pending[0] == pid)
            self._gap()
            if status & 127 == 5:
                self.exits += 1
                self.pending = (pid, origin, offset, duplicate)
            return
        row = _decode(line)
        if not row:
            self.issues['malformed'] += 1
            self._gap()
            return
        n = row['n']
        if self.last_n and n <= self.last_n:
            # A replay, duplicate, interleave or new capture without a known
            # boundary cannot be safely assigned to a new process generation.
            self.issues['nonmonotonic'] += 1
            self._gap()
            return
        self.max_n = max(n, self.max_n)
        self.last_n = n
        self.samples += 1
        row.update(offset=offset, generation=None, exec_offset=None, exit_offset=None)
        if not self.pending:
            association = 'unpaired'
        elif self.pending[0] != row['pid']:
            association = 'pid_mismatch'
        elif self.pending[3]:
            association = 'ambiguous_exit'
        else:
            _, origin, row['exit_offset'], _ = self.pending
            association = 'exit_pid_only'
            if origin:
                _, row['generation'], row['exec_offset'] = origin
                association = 'exec_exit_pid_sequence'
        self.pending = None
        row['association'] = association
        self.joins[association] += 1
        if row['pc'] != '0x0':
            key = (row['pc'], row['cache_slide'])
            if key in self.pcs or len(self.pcs) < _KEYS:
                self.pcs[key] += 1
            else:
                self.unindexed += 1
        if len(self.first) < _FIRST:
            self.first.append(row)
        else:
            self.recent.append(row)

    def report(self):
        """A detached, bounded snapshot. Raw PC buckets are observations only."""
        return dict(samples=self.samples, sigtrap_exit_requests=self.exits, observed_execs=self.execs,
                    max_sample_counter=self.max_n, associations=dict(self.joins), issues=dict(self.issues),
                    first=deepcopy(self.first), recent=deepcopy(list(self.recent)),
                    omitted=self.samples-len(self.first)-len(self.recent),
                    pc_samples=[dict(pc=p, cache_slide=s, samples=c) for (p,s),c in self.pcs.items()],
                    pc_samples_over_limit=self.unindexed, text_mapping='unverified')


def annotate(report, catalog, bases):
    """Use only a caller-verified 22G100 text index and matching image metadata.

    PC is a saved register; LR and unwind returns yield *candidate* call sites.
    The main executable base does not prove its text extent. Never subtract the
    shared-cache slide to classify an unrelated address as SpringBoard code.
    """
    if catalog.get('build') != '22G100' or catalog.get('product') != 'iPhone15,3':
        return
    ranges = catalog['ranges']
    def locate(token, slide, is_return=False):
        raw = int(token, 16)
        if not raw or slide % 4096 or slide > catalog['max_slide']:
            return None
        addr = raw - slide
        pc = addr - (4 if is_return else 0)
        i = bisect_right(bases,pc)-1
        if i < 0 or pc >= ranges[i][1]:
            return None
        start, _, image = ranges[i]
        return dict(image=image, offset_hex=hex(pc-start), cache_pc=hex(pc),
                    kind='call_site_candidate' if is_return else 'saved_pc')
    for row in report['first'] + report['recent']:
        slide = int(row['cache_slide'],16)
        row['pc_text'] = locate(row['pc'],slide)
        row['lr_text'] = locate(row['lr'],slide,True)
        row['frames_text'] = [locate(token,slide,i!=0) for i,token in enumerate(row['addresses'])]
    counts = Counter()
    for bucket in report['pc_samples']:
        text = locate(bucket['pc'],int(bucket['cache_slide'],16))
        if text:
            counts[text['cache_pc']] += bucket['samples']
    report.update(text_mapping='22G100_cache_text_candidates', cache_pc_samples=dict(counts))
