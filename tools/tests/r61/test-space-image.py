#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read one offline R61 image and its source archive, never a device or session."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import runpy
import struct
import subprocess
import sys
import tempfile

if not __debug__:
    raise SystemExit('assertions required')
ROOT = Path(__file__).resolve().parents[3]
cli = argparse.ArgumentParser(description=__doc__)
cli.add_argument('boot', help='R61 candidate, exact 16-character lowercase BOOT_ID')
opts = cli.parse_args()
assert re.fullmatch('[0-9a-f]{16}', opts.boot)
reader = runpy.run_path(str(ROOT/'tools/check-plr-cellular.py'))
folder = reader['OUT']/opts.boot
assert folder.is_dir() and not folder.is_symlink()
assert all((folder/n).is_file() and not (folder/n).is_symlink() for n in ('boot.json','boot.img'))
boot = reader['read_json'](folder/'boot.json')
assert boot['nonce'] == opts.boot and boot['machine'] == 'PLR110' and boot['donor'] == 'D74AP'
assert boot['build'] == '22G100'
payload = boot['payload']
checks = payload['gpuaddon_checks']
assert checks.get('local_ui') is True and checks.get('data_space_v1') is True
assert [s for s in payload['kernel_args'] if s.startswith('plr-ui-lag=')] == ['plr-ui-lag=1']
sys.path.insert(0,str(ROOT/'port-full74/device/scripts'))
import plr_addon_verify as addon

data = reader['read_payload'](folder, boot)
blob = data['kernel.macho.gpuaddon']
assert reader['sha'](blob) == payload['gpuaddon_sha256']
program = addon.entries(blob)['input-bin/fuxi-logdump']
assert all(m in program for m in (b'PLR fswatch v1 ',b'PLR fsbegin v1 ',b'PLR fsstat v1 ',b'/private/var\0',
                                  b'FXUI v2 us=',b'PLR uistream v1 ',b'PLR uistat v2 '))
assert b'privacy=protected' not in program and b'PLR ramwatch v1 ' in data['kernel.macho']

path = 'EFI/UniXNU/Payloads/kernel.macho.trustcache'
cache = subprocess.check_output([reader['MCOPY'], '-i', f'{folder}/boot.img@@8392704', '::/'+path, '-'],
                                env=dict(os.environ,MTOOLSRC='/dev/null',TZ='UTC'), timeout=60)
assert reader['sha'](cache) == payload['files'][path] == payload['trust_bundle_sha256']
count, _, _, start = struct.unpack_from('<4I',cache)
ver, _, n = struct.unpack_from('<I16sI',cache,start)
assert count == 3 and ver == 2 and start+24*(n+1) == len(cache)
hashes = [cache[p:p+20].hex() for p in range(start+24,len(cache),24)]
assert hashes == payload['owner_cdhashes']
with tempfile.TemporaryDirectory() as scratch:
    exe = Path(scratch)/'fuxi-logdump'
    exe.write_bytes(program)
    subprocess.run(['codesign','--verify','--strict',exe],check=True)
    desc = subprocess.run(['codesign','--display','--verbose=4',exe],text=True,capture_output=True,check=True)
    cdhash = re.search(r'^CDHash=([a-f0-9]{40})$',desc.stderr,re.MULTILINE)[1]
    assert hashes.count(cdhash)==1 and 'Page size=4096' in desc.stderr
    symbols = subprocess.check_output(['xcrun','nm','-uj',exe],text=True).splitlines()
    assert {'_dispatch_after','_statfs'} <= set(symbols)

digests = {}
for names,base,part in (
    (('PlrDataSpace.h','PlrTestLog.inc','PlrUiTrace.h'),'port-full74/device/package','device/package'),
    (('build-plr-userspace.py','plr_addon_verify.py'),'port-full74/device/scripts','device/scripts'),
    (('plrspace.py','plrprogress.py','plrui.py','plrlogprivacy.py'),'work/full74','')):
    for name in names:
        source, archive = ROOT/base/name, folder/'source'/part/name
        assert source.read_bytes()==archive.read_bytes(),name
        digests[name]=hashlib.sha256(archive.read_bytes()).hexdigest()
print(json.dumps(dict(boot=opts.boot,image_sha256=boot['image_sha256'],producer_bytes=len(program),
                      producer_sha256=reader['sha'](program),cdhash=cdhash,data_space_v1=True,
                      matching_sources=digests,hardware='unverified'),indent=2))
