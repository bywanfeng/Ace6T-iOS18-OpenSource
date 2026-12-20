#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Audit the R57 boot.img in touch-staged against its live build inputs without any USB access."""
import json
import os
from pathlib import Path
import runpy
import struct
import subprocess
import sys
import tomllib
import zlib

if not __debug__:
    raise SystemExit('assertions required')
root = Path(__file__).resolve().parents[3]
audit = runpy.run_path(str(root/'tools/check-plr-cellular.py'))
out, sha = audit['OUT'], audit['sha']
sys.path.insert(0, str(root/'port-full74/device/scripts'))
import plr_addon_verify as addon

token = (out/'touch-staged').read_text().strip()
assert len(token) == 16 and all(c in '0123456789abcdef' for c in token)
folder = out/token
boot = audit['read_json'](folder/'boot.json')
payload = boot['payload']
assert token == boot['nonce'] and boot['machine']=='PLR110' and boot['build']=='22G100'
data = audit['read_payload'](folder,boot)
assert {'wlan','bluetooth','isp'} <= audit['adt_nodes'](data['kernel.macho.adt'])
for key in ['EFI/UniXNU/unixnu.toml','EFI/UniXNU/Payloads/kernel.macho.trustcache']:
    data[Path(key).name] = subprocess.check_output(
        [audit['MCOPY'], '-i', str(folder/'boot.img')+'@@8392704','::/'+key,'-'],
        env=dict(os.environ, MTOOLSRC='/dev/null', TZ='UTC'), timeout=60)
    assert sha(data[Path(key).name])==payload['files'][key]
args = tomllib.loads(data['unixnu.toml'].decode())['entry'][0]['args']
assert len(args.encode())<1024 and args.split()==payload['kernel_args']
assert {'plr-camera=1','plr-motion=1','plr-backlight=1','ace6t-adsp-protection=1',
        'ace6t-adsp-tfa-rpc=1','ace6t-audio-amp-probe=6','ace6t-wifi-survey=6','wd=1',
        'plr-spi4=1','ace6t-buttons=1','plr-a829-uc=1','gpu-addon=1','qcom-usb-debug=1'} <= set(args.split())
assert 'plr-torch=1' not in args and 'BKNoWatchdogs' not in args
tc = data['kernel.macho.trustcache']
count, _, _, offset = struct.unpack_from('<4I',tc)
assert count==3 and sha(tc)==payload['trust_bundle_sha256']
ver, _, n = struct.unpack_from('<I16sI',tc,offset)
assert ver==2 and offset+24*(n+1)==len(tc)
trusted=[tc[i:i+20].hex() for i in range(offset+24,len(tc),24)]
assert trusted==payload['owner_cdhashes']
blob=data['kernel.macho.gpuaddon']
assert sha(blob)==payload['gpuaddon_sha256'] and blob==(out.parent/'plr110.gpuaddon').read_bytes()
checked=addon.verify(blob,out.parent/'addon-stage',trusted)
assert checked==payload['gpuaddon_checks']
# The new EFI publishes a real heap. Its matching diagnostic image must
# stop before audio DMA/donation. Retain the old check on historical stages.
audio_marker=b'PLR audio HAL maps='
if boot.get('loader_checks',{}).get('diagnostic'):
    assert audio_marker not in data['kernel.macho']
    audio_marker=b'PLR audio v1 phase=%u apm=%d rpc=%u heap=%u pool4m=%u wait_ms=%u polls=%u rc=%d assign=0 audio_dma=0 play=0'
for marker in (b'PLR backboardd BUS',b'PLR asset',audio_marker,b'PLR motion SNS service=',
               b'PLR torch PM8550',b'PLR camera AppleH13CamIn',b'PLR backlight DCS51',
               b'Ace6t WPSS passive channels=',b'network namer opened',b'Ace6t Wi-Fi DHCP phase=',
               b'ACE6T_GPU submit #',b'plr-utc',b'PerfPowerServicesExtended',b'AppleRawExternalConnected'):
    assert marker in data['kernel.macho'],marker
assert not boot['ios_booted'] and not payload['hardware_tested']
# Corrupt the first zlib stream in a private memory copy. Reject before codesign.
bad=bytearray(blob)
name_len=struct.unpack_from('<I',bad,24)[0]
bad[48+((name_len+7)&~7)]=0
try:
    addon.entries(bad)
except (AssertionError, zlib.error):
    pass
else:
    raise AssertionError('accepted corrupted stream')
print(json.dumps(dict(boot=token,sha256=boot['image_sha256'],image_bytes=boot['image_bytes'],
                      kernel_sha256=boot['kernel'],addon_sha256=sha(blob),fat_files=5,
                      addon=checked,room=43_007_120-len(blob),args_len=len(args),
                      negative_test='corruption rejected',hardware='untested'), indent=2))
