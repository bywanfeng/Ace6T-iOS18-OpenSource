"""Read-only offline acceptance of the current artifacts. --full also hashes all original and packed volumes."""
import hashlib, json, os, re, subprocess, sys, struct
from pathlib import Path as P
os.chdir(P(__file__).resolve().parents[1])
if not __debug__:raise SystemExit('do not use -O')
assert set(sys.argv[1:])<={'--full','--baseline-only'}
def load(p):return json.loads(P(p).read_text())
def sha(p):
 with P(p).open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
def check(p,h):
 assert re.fullmatch('[0-9a-f]{64}',h) and sha(p)==h,p
full='--full' in sys.argv
subprocess.run([sys.executable,'-B','scripts/recheck.py']+(['--full'] if full else []),check=True)
wireless=load('reports/wireless-recheck.json')
assert wireless['wireless'] and wireless['usb_backend']=='LIBUSB' and wireless['efisp_matches']
assert wireless['properties']['ro.build.display.id']=='PLR110_17.0.1.200(CN01)'
assert len(load('reports/coloros.json')['images'])==9
assert 'bound en0' in P('work/ipsw-net.log').read_text() and 'bound en0' in P('work/coloros-net.log').read_text()
uefi=P('work/uefi-dev/out')
ffs=load(uefi/'ffs.json')
check(uefi/'DiagnosticBds.ffs',ffs['sha256'])
check(uefi/'DiagnosticBds.from-ffs.efi',ffs['embedded_sha256'])
check(uefi/'DiagnosticBds.efi',load(uefi/'tests.json')['sha256'])
assert ffs['machine']=='0xaa64' and ffs['mutation_tests']==10
for n in ('tests','ffs-tests'):
 tests=load(uefi/(n+'.json'))
 assert tests['named_runs']==len(tests['observations'])==50 and tests['sample_runs']==64
checkpoint=uefi.parent/'checkpoint/out'
events=load(checkpoint/'tests.json')
assert events['named']+events['seeded_random']==events['service_free_replays']==79
assert events['per_byte_damage']==1024 and events['invalid_packets']==16
check(checkpoint/'checkpoint.dll',events['sha256'])
print('PASS offline EFI artifacts, FFS extraction and private checkpoint evidence',flush=True)
seed=P('work/data-seed')
audit=load(seed/'artifacts/audit.json')['verification']
assert audit['fsck_ok'] and audit['binding_rechecked'] and audit['template_entries']==227
assert audit['uuid']=='44DDDD88-A5A0-4A4C-B409-ACF1D84D80EB'
check(seed/'donor-22G100/data.dbr',audit['encoded_sha256'])
assert sha(seed/'donor-22G100/data.dbr')=='a5842a0ddfe94f0b515d765576d78075a1b06482d74b88497005184829daa7e9'
if full:check(seed/'donor-22G100/data.cdr',audit['raw_sha256'])
assert load(seed/'artifacts/sparse.json')['all_logical_pages_compared_twice']==524288
for mode in ('normal','sanitized'):
 text=(seed/('artifacts/driver-'+mode+'.log')).read_text()
 assert text.count('refusals_without_changes=2')==4 and 'PASS two complete 2 GiB comparisons' in text
print('PASS 22G100 temporary Data seed and bounded pool tests',flush=True)
abi=load('reports/storage-abi.json')
assert abi['signatures_equal']==abi['slots']==190 and abi['unique_abstract_pattern']
assert abi['resolved_reference']+abi['resolved_xnu']==abi['source_imports']
for p,h in abi['sha256'].items():check(P('builds/iokit')/p,h)
x=P('work/xnu-build/build')
integrated=load(x/'integration/summary.json')
for lane in ('platform','combined','plus-protocols'):
 info=integrated[lane];check(x/('integration/'+lane+'.o'),info['sha256'])
 assert not info['new_strict_symbols'] and info['strict_unresolved']==load(x/'audit-bcm/summary.json')['supplemented_missing']
assert integrated['bootable'] is False and load(x/'platform-bind/handoff.json')['ufs_present'] is False
assert load(x/'spi/summary.json')['target']=='synaptics-s3910'
print('PASS XNU reference and combined partial object hashes; strict link incomplete',flush=True)
for suffix in ([''] if '--baseline-only' in sys.argv else ['','-compact']):
 plans=load('reports/ram-segments'+suffix+'.json')
 assert sorted(v['volume'] for v in plans)==['OS','SystemOS']
 placement=load('reports/placement'+suffix+'.json')
 staged=load('reports/staging'+suffix+'.json')
 actual=(seed/'donor-22G100/data.dbr').stat().st_size;raw=0;slots=1;messages=1
 for v in plans:
  name=v['volume'];pack=load('reports/'+('compact' if suffix else 'packed')+'-'+name+'.json')
  readback=load('reports/'+('compact-' if suffix else '')+'reopen-'+name+'.json')
  assert readback['archive_sha256']==pack['archive_sha256'] and readback['random_reads_including_edges']>=2048
  old=load('reports/packed-'+name+'.json')
  seg=load('reports/segments'+suffix+'-'+name+'.json')
  assert v['raw_bytes']==pack['sequential_readback_bytes']==seg['exact_bytes']==old['raw_bytes']
  assert seg['segments']==len(v['pieces'])==seg['segment_crossings']+1 and seg['random']==1024 and seg['reject_tests']==12
  assert v['image_sha256']==old['sha256']==pack['sha256'] and pack['signed_table_matches']
  assert v['source']==pack['directory'] and re.fullmatch(r'RAM-[0-9A-Za-z]{6}',v['source'])
  base=P('packages/ramroot')/v['source']
  pos=frames=0
  for z in v['pieces']+[v['index']]:
   assert z['offset']==pos and z['first_frame']==frames and 0<z['n']<=256<<20
   pos+=z['n'];frames+=z['frame_count']
  assert frames==v['frame_count'] and pos==pack['packed_bytes']==(base/'root.zst').stat().st_size
  check(base/'root.vroot',v['proof']['sha256'])
  if full:
   check(base/'root.zst',pack['archive_sha256'])
   with (base/'root.zst').open('rb') as f:
    for z in v['pieces']+[v['index']]:
     assert f.tell()==z['offset'] and hashlib.sha256(f.read(z['n'])).hexdigest()==z['sha256']
  if suffix:
   assert pack['level_requested']==15 and old['packed_bytes']-pos==pack['saved_bytes']>0
   assert sha(P('packages/ramroot')/old['directory']/'root.vroot')==v['proof']['sha256']
  else:
   rq=load('reports/requests-'+name+'.json')
   assert rq['concurrent_reads']==3072 and rq['offline_rejected'] and rq['reentrant']
  actual+=pos+v['proof']['n'];raw+=v['raw_bytes'];slots+=len(v['pieces'])+2
  messages+=sum((z['n']+4194303)//4194304 for z in v['pieces']+[v['index'],v['proof']])
 assert raw==12373196800 and actual==staged['received'] and slots==staged['slots'] and messages==staged['messages']
 assert staged['mixed_reads']==staged['writes_rejected']==2048 and staged['rejects']==13
 assert staged['data_reimport_exact_test_page'] and placement['hardware_ready'] is False and placement['limited_to']==13501956096
 assert sum(placement['fragmented_simulations'].values())==500
 bc=load('reports/storage-4k'+suffix+'.json')
 dest=P('builds/iokit/bcm4k'+suffix)
 check(dest/'three-volumes.o',bc['file_sha256']);check(dest/'three.o',bc['combined_sha256']);check(dest/'used.json',bc['record_sha256'])
 assert bc['page']==4096 and bc['new_missing']==0 and bc['method_signatures_each']==190 and not bc['bootable']
 for job in load(dest/'used.json'):
  src=P(job['file']);check(src,job['source_sha256']);check(dest/(src.stem+'.o'),job['object_sha256'])
 assert (dest/'bare.undefined').read_bytes()==(dest/'three.undefined').read_bytes()
 print('PASS',suffix or 'baseline',actual,'RAM bytes,',slots,'slots,',messages,'transfers; 4K partial link,',bc['strict_missing'],'strict gaps',flush=True)
if '--baseline-only' not in sys.argv:
 dev=load('work/xnu-build/build/compare.json')
 assert dev['inputs']==1041 and dev['text_equal'] and dev['entry_file_equal'] and dev['text_bytes']==9327152
 release=load('reports/storage-4k-compact-release.json')
 assert release['three_strict_split']==release['bare_strict_split']==dict(objects=71,export_only=149)
 assert release['strict_missing']==220 and release['new_missing']==0 and not release['strict_link_ok']
 d=P('builds/iokit/bcm4k-compact-release')
 for n,k in [('three.o','combined_sha256'),('three-volumes.o','file_sha256'),('used.json','record_sha256')]:check(d/n,release[k])
 for job in load(d/'used.json'):
  src=P(job['file']);check(src,job['source_sha256']);check(d/(src.stem+'.o'),job['object_sha256'])
 ledger=load('reports/link-ledger.json')
 assert ledger['matched_names']==63 and len(ledger['other_object_refs'])==8 and len(ledger['unmet_exports'])==149
 for p,h in ledger['hashes'].items():check(p,h)
 lookup=load('reports/closure.json')['results']
 assert lookup['BCM2837']['compile_exit'] and lookup['BCM2837-RELEASE']['compile_exit']==0
 assert lookup['BCM2837-RELEASE']['object_sha256']==release['compile_only_pmap']
 for n in ('VMAPPLE','BCM2837-RELEASE'):
  t=P('builds/closure')/n
  check(t/'pmap.o',lookup[n]['object_sha256'])
  assert {'_sart_bootstrap','_uat_bootstrap','_ptep_get_iommu'}<=set(load(t/'delta.json')['remaining'])
 print('PASS repeat build, 4K RELEASE analysis, dependency and symbol evidence',flush=True)
 display=P('work/display-abi');a=load(display/'abi.json')
 assert a['hid']['bcm_source_api']['equal_in_overlap']==a['hid']['source_api']['slots']==207
 assert a['hid']['ios17_header']['mismatch_count']==36
 assert a['legacy']['compiled_mobile_vs_legacy']['equal_in_overlap']==168 and a['legacy']['fixture_method_slots']['getDisplayDimensions']==251
 assert not a['runtime_tested'] and not a['binary_modifications']
 for p,h in a['sha256'].items():check(display/p,h)
 ge=(display/'geometry.log').read_text()
 assert ge.count('guards=intact')==4 and ge.count('PASS synthetic S3910')==2
 assert 'max_pixel_delta=2 mismatched_mode_delta=12' in ge
 cpu=load('reports/cpu.json')
 assert len(cpu['cores'])==8 and {'paca','pacg','bti'}<=set(cpu['common'])
 w=load('reports/write-audit.json')
 assert w['safe_to_boot'] is False and len(w['facts'])==17
 for p,info in w['objects'].items():
  check(p,info['sha256']);assert not info['matched_blocked_names']
 for fact in w['facts']:
  p=P('work/uefi-dev/staging/uefi/mu')/fact['path'];check(p,fact['sha256'])
  assert p.read_text().splitlines()[fact['line']-1].strip()==fact['text']
 print('PASS HID/display comparison, 17 traced firmware source locations, standalone import hashes',flush=True)
print('OFFLINE CHECK PASSED. No boot, display, touch, storage safety or rollback on hardware verified.')
