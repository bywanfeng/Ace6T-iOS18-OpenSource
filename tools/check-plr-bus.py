#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Correlate PLR110 backboardd exits with fault and scanout diagnostics.

Accept a single full74 boot through check-plr-cellular.py's archive checks.
Only xnu.log is counted. Output omits copied log lines and raw user addresses.
A diagnostic sample or successful parsing cannot establish hardware acceptance.
"""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import re
import runpy

EXEC = re.compile(r'^PLR exec (\d+) backboardd\b')
EXIT = re.compile(r'^PLR exit request (\d+) backboardd wait-status=([a-f0-9]+)\b')
BUS = re.compile(r'^PLR backboardd BUS n=\d+ pid=(\d+) pc=([a-f0-9]+) cacheSlide=([a-f0-9]+)\b')
STACK = re.compile(r'^PLR backboardd pid=(\d+) sig=10 base=[a-f0-9]+ cacheSlide=([a-f0-9]+)\b')
PC = re.compile(r'^\s+PC ([a-f0-9]+)\b')
FAULT = re.compile(
    r'^PLR BB fault n=(\d+) pid=(\d+) pc=([a-f0-9]+) cacheSlide=([a-f0-9]+) '
    r'esr=([a-f0-9]+) code=([a-f0-9]+) map=(-1|[012]) prot=([a-f0-9]+) attr=([a-f0-9]+) '
    r'off=([a-f0-9]+) size=([a-f0-9]+) span=([a-f0-9]+) room=([a-f0-9]+) '
    r'pair=([01]) mod16=(\d+)\b')
SHAPE = re.compile(r'^PLR surface bounds ok=([01]) n=(\d+) w=(\d+) h=(\d+) stride=(\d+) '
                   r'alloc=(\d+) length=(\d+) format=([a-f0-9]+) planes=(\d+)\b')
TAIL = (0x20cf92114, 0x20cf92118)  # 22G100 D74AP only


def site(pc, slide):
    """Slide subtraction alone does not prove membership in the shared cache."""
    return hex(pc - slide) if 0 <= slide < pc < (1 << 56) else None


def fault(row, line):
    num, pid, pc, slide, esr, code, found, prot, attr, off, size, span, room, pair, mod = (
        int(value, 10 if i in (0, 1, 6, 13, 14) else 16)
        for i, value in enumerate(row.groups()))
    if not site(pc, slide) or esr >> 26 != 0x24 or mod >= 16 or attr > 0x101:
        raise ValueError('inconsistent data abort')
    dfsc = esr & 63
    flags = []
    if dfsc == 0x21:
        flags.append('alignment')
    if not found:
        flags.append('far_unmapped')
    if found == 1 and esr & 64 and not prot & 2:
        flags.append('far_not_writable')
    if attr <= 0xff:
        flags.append({0: 'device_nGnRnE', 0x44: 'normal_nc'}.get(attr, 'other_attr'))
    if span and pc - slide in TAIL and pair and esr & 64:
        flags.append('bzero_tail_far_matches')
        if mod:
            flags.append('tail_unaligned_16')
        if room:
            flags.append('crosses_start_entry' if span > room else 'within_start_entry')
    return pid, dict(line=line, sequence=num, pc_minus_slide=site(pc, slide),
                     dfsc=hex(dfsc), write=bool(esr & 64), code=hex(code),
                     mapping={-1: 'unknown', 0: 'absent', 1: 'direct', 2: 'submap'}[found],
                     prot=prot, attr=hex(attr) if attr <= 0xff else None,
                     offset=off, size=size, span=span or None, room=room or None,
                     pair_matches=bool(pair) if span else None, mod16=mod if span else None,
                     observations=flags)


def shape(row, line):
    ok, num, w, h, stride, alloc, length, fmt, planes = (
        int(value, 16 if i == 7 else 10) for i, value in enumerate(row.groups()))
    errors = [name for name, bad in (
        ('width', w != 1290), ('height', h != 2796), ('format', fmt != 0x42475241),
        ('planes', planes != 0), ('stride', stride < 4*w or stride > 65536 or stride % 4),
        ('short_allocation', alloc < stride*h), ('short_descriptor', length < alloc)) if bad]
    return dict(line=line, seq=num, accepted=bool(ok), width=w, height=h, stride=stride,
                allocation=alloc, descriptor=length, issues=errors,
                matches_gate=bool(ok) == (not errors))


def summarize(xnu):
    lines = xnu.split('\n')
    pending, closed, exits, surfaces = defaultdict(list), {}, [], []
    sampled = Counter()
    malformed = seen = 0
    for idx, text in enumerate(lines, 1):
        if row := EXEC.match(text):
            pid = int(row[1])
            pending.pop(pid, None)
            closed.pop(pid, None)
        elif row := EXIT.match(text):
            pid = int(row[1])
            candidates = pending.pop(pid, [])
            closed.pop(pid, None)
            if int(row[2], 16) & 127 == 10:
                record = dict(line=idx, pid=pid, preceding_faults=candidates, exit_pcs=[])
                exits.append(record)
                closed[pid] = record
        elif row := FAULT.match(text):
            try:
                pid, event = fault(row, idx)
            except ValueError:
                malformed += 1
                continue
            seen += 1
            pending[pid].append(event)
        elif row := SHAPE.match(text):
            surfaces.append(shape(row, idx))
        elif text.startswith(('PLR BB fault ', 'PLR surface bounds ')):
            malformed += 1
        else:
            # Exit markers are printed *after* the request. A replay of the first
            # stack never fills a different PID, or counts a second time.
            if row := BUS.match(text):
                pid, pc, slide = int(row[1]), int(row[2], 16), int(row[3], 16)
            elif (row := STACK.match(text)) and idx < len(lines) and (next_pc := PC.match(lines[idx])):
                pid, pc, slide = int(row[1]), int(next_pc[1], 16), int(row[2], 16)
            else:
                continue
            value = site(pc, slide)
            if value and pid in closed and value not in closed[pid]['exit_pcs']:
                closed[pid]['exit_pcs'].append(value)

    for record in exits:
        prior = {f['pc_minus_slide'] for f in record['preceding_faults']}
        later = set(record['exit_pcs'])
        choices = prior or later
        record['exit_disagrees'] = bool(prior and later and prior != later)
        record['source'] = ('fault' if prior else 'exit') if len(choices) == 1 else (
            'ambiguous' if choices else 'missing')
        if len(choices) == 1:
            sampled[next(iter(choices))] += 1
    return dict(sigbus_exits=len(exits), samples_by_source=dict(Counter(x['source'] for x in exits)),
                pc_minus_slide_samples=dict(sampled), exits=exits,
                unpaired_faults=seen - sum(len(x['preceding_faults']) for x in exits),
                malformed_lines=malformed, surface_samples=surfaces)


def audit(token):
    cell = runpy.run_path(str(Path(__file__).with_name('check-plr-cellular.py')))
    source = cell['inspect'](token)
    report = dict(boot=source['boot'], hardware_acceptance='unverified', capture='absent', runtime=None)
    if 'xnu.log' in source['archive_logs']:
        raw = (cell['OUT']/source['boot']/'xnu.log').read_bytes()
        report.update(capture='correlated', runtime=summarize(raw.decode('utf8', 'replace')))
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('boot', help='16-digit boot ID, pending, staged, or touch-staged')
    print(json.dumps(audit(parser.parse_args().boot), indent=2))
