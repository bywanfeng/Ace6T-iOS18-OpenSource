#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Verify the published R58 summary without any firmware, device or local archives."""
import json
from pathlib import Path
import re

if not __debug__:
    raise SystemExit('assertions required')
docs = Path(__file__).resolve().parents[3]/'docs'
data = json.loads((docs/'R58-checks.json').read_bytes())
image, cases, mpss = data['image'], data['comparison'], data['mpss']
assert data['revision'] == 'R58' and data['hardware_acceptance'] == 'unverified'
assert image['boot'] == cases[-1]['boot'] == 'da5205508c18e746'
assert image['sha256'] == cases[-1]['image'] and image['hardware'] == 'untested'
assert not image['submitted'] and image['capture'] == 'absent'
assert [x['boot'] for x in cases[:3]] == ['f32ca18d2e079845','6e1ef5e93d214c36','b4a26500e84d7ca8']
assert all(x['capture'] == 'absent' and x['runtime'] is None for x in cases[1:])
assert cases[0]['capture'] == 'correlated' and cases[0]['runtime']['observations']['ui_sigbus'] == 12
assert cases[0]['runtime']['backboardd_intervals_s']['median'] == 53.807
assert image['addon']['bytes'] + image['room'] == 43_007_120 and image['fat_files'] == 5
assert image['mpss'] == 'metadata_only' and not image['active_modem_client']
assert not data['bridge']['linked'] and not data['bridge']['fileset']['baseband']
assert data['isolated']['client']['linked'] and not data['isolated']['packaged']
assert not data['voice_hal']['packaged'] and not data['isolated']['hardware']
assert mpss['descriptor']['assign_count'] == 1 and mpss['assignment'] == ['dsm_partition_1_mem']
assert not mpss['pas_executed'] and mpss['memory_model']['model_only']
assert mpss['firmware']['image']['aligned_bytes'] == 66_043_904 and not mpss['firmware']['device_transfer']
assert all(status == 'unverified' for status in data['cellular_status'].values())
assert mpss['mcfg']['hw_index_matches'] == 0 and mpss['mcfg']['tests']['real_files'] == 5
assert image['sha256'] in (docs/'R58-RESULTS.md').read_text()
for doc in docs.glob('R58-*.md'):
    for url in re.findall(r'\]\(([^()]+)\)', doc.read_text()):
        if '://' not in url:
            assert (doc.parent/url.split('#')[0]).exists(), (doc, url)
print('PASS archived R58 evidence, source links and hardware exclusions')
