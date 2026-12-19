"""Read-only host verification. Never invokes adb, USB, fastboot or network services."""
from pathlib import Path as P
import json,hashlib,os,sys
os.chdir(P(__file__).resolve().parents[1])
if not __debug__:raise SystemExit('use normal Python mode')
def sha(p):
 with P(p).open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
def read(p):return json.loads(P(p).read_text())
data=read('device/manifest.json')
assert len(data)==31 and len({r['path'] for r in data})==31
for r in data:
 p=P('device')/r['path'];assert r['size']==p.stat().st_size and r['sha256']==sha(p),p
print('PASS 31 device inputs')
back=P('backups/PLR110_C11_20261216-120658')
for name in ['efisp.img','efisp.second.img']:
 assert (back/name).stat().st_size==3145728 and sha(back/name)=='42a373d67e8d30e399a0c03ba674e4343055e8c39e8ddb7764bc91685347556b'
print('PASS both efisp copies')
ota=read('reports/coloros.json')
assert ota['payload_signed_by']==ota['metadata_signed_by']=='local_OTA.x509.pem'
for n,i in ota['images'].items():
 assert i['extracted'] and sha('packages/ColorOS-C11-stock/'+n+'.img')==i['stock_sha256']
assert sorted(n for n,i in ota['images'].items() if not i['match'])==['abl','init_boot']
print('PASS 9 stock images, live differences: abl, init_boot')
pe=read('builds/diagnostic-tests.json')
assert pe['sha256']==sha('builds/diagnostic.efi') and len(pe['cases'])==11
assert read('reports/identity-check.json')['port_fields_match'] and read('reports/profile.json')['board']['board']['example']
assert b'ufs' not in P('builds/plr110-ios18-host.dtb').read_bytes().lower()
print('PASS diagnostic PE digest, 11 emulated cases, diagnostic tree and profile consistency')
if '--full' in sys.argv:
 apple=read('reports/ios18.json')
 assert sha('packages/PLR110_17.0.1.200_CN01_C11.zip')==ota['sha256']
 assert sha(P('packages')/apple['archive'])==read('packages/ipsw.json')['sha256sum']
 assert sha('packages/ipsw/22G100/kernelcache.decompressed')==read('work/ios18/donor-reference.json')['profile']['kernelcache_sha256_decompressed_macho']
 assert len(apple['verified_volumes'])==2
 for r in apple['verified_volumes']:
  assert sha('packages/ipsw/22G100/'+r['name']+'.raw.dmg')==r['sha256'] and r['signed_table_matches']
 print('PASS complete packages, kernelcache, both raw volumes')
