#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Extend R57 checks on the current stage with actual R58 bytes and guardrails."""
import contextlib
import hashlib
import io
import json
from pathlib import Path
import runpy

if not __debug__:
    raise SystemExit('run without -O')
root = Path(__file__).resolve().parents[3]
original = root/'tools/tests/r57/test-image.py'
buffer = io.StringIO()
with contextlib.redirect_stdout(buffer):
    stage = runpy.run_path(str(original))
info = json.loads(buffer.getvalue())
data = stage['data']
k = data['kernel.macho']
entries = stage['addon'].entries(data['kernel.macho.gpuaddon'])
folder = stage['folder']
archive = folder/'source'
args = stage['args'].split()
assert not (folder/'submitted.json').exists() and not (folder/'xnu.log').exists()
assert not any('mpss' in arg or 'baseband' in arg for arg in args)
assert 'baseband' not in stage['audit']['adt_nodes'](data['kernel.macho.adt'])
for marker in (b'PLR MPSS v1 sample=%u result=%u items=%u state=%u restart=%u',
               b'PLR BB fault n=%u pid=%d pc=%llx', b'PLR surface bounds ok=%u n=%u',
               b'ACE6T_GPU submit #', b'Ace6t WPSS passive channels=', b'PLR backboardd BUS'):
    assert marker in k, marker
for key in (b'PLR58OFF', b'plr58_mpss_link_attach', b'plr58_mpss_query'):
    assert key not in k
worker = b'PLR radio worker_bytes=%u auto_start=0' in k
if worker:
    # R59 embeds a dormant client. Active service registration and the
    # upstream hardware owner are still excluded from the production image.
    assert all(key in k for key in (b'_plr_mpss_glink_send', b'_plr59_poll', b'_plr59_owner_bytes'))
    assert not any(key in k for key in (b'PongBaseband', b'pong_modem_start_optional',
                                        b'pong_baseband_transport_start', b'Pong registration wire'))
else:
    assert b'plr_mpss_glink_send' not in k
assert all('modem' not in key.lower() and 'mpss' not in key.lower() for key in entries)
assert all(key.startswith('audio/Ace6tAudio.driver/') for key in entries if key.startswith('audio/'))
local_ui = info['addon'].get('local_ui',False)
collector = entries['input-bin/fuxi-logdump']
if local_ui:
    assert local_ui is True and args.count('plr-ui-lag=1')==1
    assert b'FXUI v2 us=' in collector and b'PLR uistat v2' in collector
    assert b'privacy=protected' not in collector and b'critical lines throttled' not in collector
else:
    assert b'privacy=protected event=timeout' in collector and b'FXUI v2 us=' not in collector
for local in ('plrlogprivacy.py', 'xnuusb.py'):
    assert (archive/local).read_bytes() == (root/'work/full74'/local).read_bytes()
assert (folder.parent/'pending').read_text().strip() != info['boot']
reference = folder.parent/'6e1ef5e93d214c36/boot.img'
if reference.exists():
    assert hashlib.sha256(reference.read_bytes()).hexdigest() == '76f2781d11900f717b15760a54ca40f824cf91cec6ac16158d3c2895c325c49e'
build = Path(json.loads((root/'port-full74/resolved.json').read_bytes())['output'])
probe = (build/'tree/build/plr-touch/plr-peripherals/Ace6tWifiProbe.cpp').read_text()
assert 'if ((scanId == 0xa001 && last == 2) || result)' in probe
assert 'if (last == 2 || last == 0x40)' in probe
assert probe.index('reportScan(0);') < probe.index('reportScan(status);')
assert b'Ace6t WPSS passive visited=' in k
info.update(dormant_client=worker, mpss='metadata_only', active_modem_client=False, cellular_log_filter=not local_ui,
            backboardd_fault_probe=True, surface_bounds_probe=True, original_voice_plugin=False,
            capture='absent', submitted=False)
print(json.dumps(info, indent=2))
