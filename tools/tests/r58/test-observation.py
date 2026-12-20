#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""A metadata bit is not authentication or a counted restart."""
from pathlib import Path
import runpy
check = runpy.run_path(str(Path(__file__).resolve().parents[2] / 'check-plr-run.py'))['mpss_metadata']
log = 'PLR MPSS v1 sample={} result={} items={} state={} restart={}\n'
report = check(''.join(log.format(*r) for r in [(0, 0, 2, 6, 1), (0, 0, 2, 6, 1),
    (1, 7, 3, 0, 0), (2, 0, 2, 143, 1), (3, 0, 0, 2, 1), (4, 0, 2, 16, 1),
    (5, 2, 9, 0, 1), (6, 15, 2, 0, 0), (7, 0, 32, 0, 0)]) + 'PLR MPSS v1 truncated')
assert report['rejected'] == 7 and len(report['samples']) == 3
a, b, c = report['samples']
assert a['ready_bit'] and a['handover_bit'] and not a['fatal_bit'] and a['restart_done_bit']
assert 'ready_bit' not in b and b['result'] == 'bad_inbound'
assert c['shutdown_ack_bit'] and c['stop_ack_bit'] and c['fatal_bit'] and c['ready_bit']
assert report['liveness'] == report['authentication'] == 'unverified' and not check('')['samples']
print('PASS bounded MPSS metadata, duplicates, ambiguous states, no runtime acceptance')
