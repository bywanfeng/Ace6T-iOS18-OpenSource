#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Host-only Wi-Fi log filtering and failure counters. No radio or device access."""
from pathlib import Path
import runpy

if not __debug__:
    raise SystemExit('assertions required')
root = Path(__file__).resolve().parents[3]
Filter = runpy.run_path(str(root/'work/full74/plrlogprivacy.py'))['Filter']
summarize = runpy.run_path(str(root/'tools/check-plr-run.py'))['summarize']


def stream(data, block):
    f = Filter()
    result = b''.join(f.push(data[i:i+block]) for i in range(0, len(data), block)) + f.finish()
    assert len(result) == len(data)
    assert b'canary' not in result and b'1790000000' not in result
    return result


prefix = b'FXLOG 1790000000.000 ace6t-wifi-dhcp[75] station='
survey = b'Ace6t Wi-Fi survey: SMEM=0 state=0 GLINK=32/16384/0 WLAN=ffffffff direct=ffffffff\n'
lease = prefix + b'en0 config=0 link=1 ipv4=1 lease=1\r\n'
data = (survey + lease + prefix + b'none config=6 link=-1 ipv4=-1 lease=-1\n' +
        prefix + b'en3 config=16 link=0 ipv4=0 lease=-1\n' +
        prefix + b'en31 config=0 link=1 ipv4=0 lease=-1\n' +
        b'ACE6T_ADSP release WPSS stage=6\n'
        b'Ace6t WPSS start stage=6 frames=0 country=4e43 dhcp=1\n'
        b'Ace6t WPSS skipped stage=6 smem=0 state=2\n'
        b'Ace6t WPSS worker failed=4\n'
        b'Ace6t WPSS network start=17\nAce6t WPSS network start=0\n'
        b'Ace6t WPSS boot phase=47 status=17 cmd=0 secure=0 state=2\n'
        b'Ace6t WPSS passive channels=26 capacity=26\n'
        b'Ace6t WPSS passive visited=0 permitted=0 reason=255 result=60\n'
        b'Ace6t Wi-Fi scan count=0 status=0\nAce6t Wi-Fi scan count=4 status=60\n')
expected = data.replace(b'1790000000', b'[redacted]')
for size in (1, 7, 4096):
    assert stream(data, size) == expected
    assert stream(expected, size) == expected
for bad in (lease[:-2] + b' canary\n', survey[:-1] + b' canary\n', lease.replace(b'en0', b'en32'),
            lease.replace(b'lease=1', b'lease=2'), lease.replace(b'config=0', b'config=canary'),
            lease.replace(b'ace6t-wifi-dhcp', b'CommCenter'), lease[:-2],
            b'Ace6t Wi-Fi: association request ssidBytes=1 keyBytes=1 canary\n'):
    masked = stream(bad, 1)
    assert b'station=' not in masked and b'GLINK' not in masked
summary = summarize(expected.decode(), '')
assert summary['fxlog_lines_for_target_processes']['ace6t-wifi-dhcp'] == 4
counts = summary['observations']
for name in ('survey', 'adsp_released', 'worker', 'worker_failed', 'skipped', 'boot_failed',
             'net_start_failed', 'passive_started', 'passive_failed', 'empty_scan', 'scan_failed',
             'no_station', 'config_failed', 'link_no_ipv4', 'dhcp_lease'):
    assert counts['wifi_'+name] == 1, name
assert not counts['wifi_nonempty_scan'] and not counts['wifi_associated']
print('WCN7750 log fixtures passed')
