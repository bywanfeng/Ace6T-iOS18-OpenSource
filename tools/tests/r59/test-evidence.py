#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Pin the R59 evidence and verify that revision's own archived sources when present."""
import argparse
import hashlib
import json
from pathlib import Path

if not __debug__:
    raise SystemExit('assertions required')
root=Path(__file__).resolve().parents[3]
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--require-archive',action='store_true',help='fail when the local R59 archive is absent')
opts=parser.parse_args()
raw=(root/'docs/R59-checks.json').read_bytes()
assert hashlib.sha256(raw).hexdigest()=='70c3ccd54e0207e73d82e147ba7a85d3baf031f67ec8ce4f3cd4ac5ea5744463'
e=json.loads(raw)
image,baseline,linked=e['image'],e['before_install'],e['current']
assert e['revision']=='R59' and e['hardware_acceptance']=='unverified' and e['hardware_passes']==0
assert image['boot']==e['archives'][-1]['boot']=='9cd56ad020ba9e18'
assert image['sha256']==e['archives'][-1]['image']=='b50970f7bc14c9c42a2fb094fe6e79ce3a86a12d238b05c6acea36417a7e7cfa'
assert image['native']==linked['native'] and image['kernel_sha256']==linked['collection']
assert image['board_archive']==linked['archive'] and image['image_bytes']==184717312
assert image['dormant_client'] and not image['active_modem_client'] and not image['submitted']
assert not any(image[k] for k in ('installed_abm','auto_start','installed_mpss_firmware'))
assert image['addon']['cdhashes']==8 and image['required_symbols']==22
assert not e['static']['adt_baseband'] and e['static']['commcenter_static_prediction_only']=='noncellular'
assert not linked['hardware_checked'] and not linked['installed_abm']
assert linked['installed_owner'] and linked['installed_qrtr'] and len(linked['installed'])==4
keys=['service','service_qrtr','service_qrtr_runtime']
assert [len(baseline[k]['unresolved']) for k in keys]==[6,4,0]
assert all(linked[k]['linked'] and not linked[k]['unresolved'] for k in keys+['integrated'])
assert all(row['capture']=='absent' for row in e['archives'][1:])
# The active package now evolves independently of this historical, pre-submit snapshot.
# Keep a portable check of all fourteen digests. Never substitute the current checkout.
assert len(linked['package_headers'])==12
sources={**linked['package_headers'],
         'PlrMpssClient.cpp':linked['units']['owner']['source'],
         'PlrModemRuntime.cpp':linked['units']['runtime']['source']}
manifest=json.dumps(sources,sort_keys=True,separators=(',',':')).encode()
assert hashlib.sha256(manifest).hexdigest()=='38b5de1b77115eca64e3752c7e19c3bb5f7895f61308cfd04618122afc7f09e5'
archive=root/'work/full74/out'/image['boot']
if archive.exists() or archive.is_symlink() or opts.require_archive:
    assert archive.is_dir() and not archive.is_symlink(),archive
    meta=json.loads((archive/'boot.json').read_bytes())
    assert meta['nonce']==image['boot'] and meta['image_sha256']==image['sha256']
    assert meta['image_bytes']==image['image_bytes']
    pkg=archive/'source/device/package'
    assert pkg.resolve()==archive.resolve()/'source/device/package'
    for name,digest in sources.items():
        file=pkg/name
        assert file.is_file() and not file.is_symlink(),name
        assert hashlib.sha256(file.read_bytes()).hexdigest()==digest,name
    print('PASS R59 archived source hashes, 12 headers and 2 implementation files')
else:
    print('SKIP R59 source bytes, archive absent. Pinned source manifest verified.')
files,transfer=e['delivery'],e['transfer']
assert files['owner_ram_replay'] and not any(files[k] for k in ('device_access','nv_included','boot_payload_changed'))
assert files['aggregate_bytes']==files['files_bytes']+files['firmware_bytes']==88406143
assert transfer['qrtr']['verified_bytes']==files['files_bytes']==22362239
assert not transfer['oem']['actual_rrq_observed'] and not transfer['radio_access']
assert transfer['qrtr']['files']==6 and transfer['qrtr']['blocked']==8
assert e['board']['APPS_WAN']['CONS']['pipe']==24 and not e['board']['wda_observed']
print('PASS R59 pre-submit evidence, image metadata, link stages and hardware exclusions')
