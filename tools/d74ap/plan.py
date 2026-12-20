"""Generate D74AP tables with the existing segmented archive reader and the actual local anchor."""
from audit import HERE,PROJECT,sha256_file,write
from pathlib import Path
import json,os,sys,hashlib
if not __debug__: raise RuntimeError('Assertions required')
def get(name):return json.loads((HERE/name).read_text())
data=get('data.json')
vol=get('volumes.json')
a=get('policy.json')['anchor_sha256']
assert sha256_file(PROJECT/data['seed_path'])==data['seed_sha256']
for name in ['OS','SystemOS']:
    assert get('compact-'+name+'.json')['proof_sha256']==sha256_file(PROJECT/'packages/d74ap/policies'/name/'manifest.bin')
s=(PROJECT/'scripts/make-root-plan.py').read_text()
for old,new in [
    ('Bind D64AP','Bind D74AP'),("P('builds/ramroot/compact' if compact else 'builds/ramroot')","P('work/island/host')"),
    ('reports/ram-segments-compact.json','work/island/segments.json'),
    ("P('packages/ramroot')","P('packages/d74ap/ramroot')"),
    ('work/ios18/nuwa-locked/scripts/policies/ios-18.6.2-22G100','packages/d74ap/policies'),
    ("json.loads(P('work/ios18/donor-reference.json').read_text())['raw_apfs']","json.loads(P('work/island/volumes.json').read_text())"),
    ("P('reports/'+source","P('work/island/'+source"),
    ('ce81b832ab497c542cfe02ee1accb2368e5636db849d85603fcda550f81aa4c0',a),
    ("info['saved_bytes']>0","info['packed_bytes']<info['raw_bytes']")]:
    assert s.count(old)==1,old
    s=s.replace(old,new)
orig=PROJECT/'scripts/make-root-plan.py'
sys.argv=[str(orig),'--compact']
exec(compile(s,str(orig),'exec'),{'__file__':str(orig),'__name__':'__main__'})
rows=get('segments.json')
assert [e['volume'] for e in rows]==['SystemOS','OS']
sizes=[data['seed_bytes']]
for k in rows:
    sizes.extend(x['n'] for x in [k['index'],k['proof'],*k['pieces']])
assert len(sizes)==38 and max(sizes)<=256<<20
unit=1<<14
rounded=sum((n+unit-1)&-unit for n in sizes)
info=dict(source='D74AP 22G100 measured archives',hardware=False,pool_bytes=0x320000000,xnu_bytes=4<<30,
          input_count=len(sizes),span_count=len(sizes)+2,transport_bytes=sum(sizes),aligned_images=rounded,
          usb_blocks=sum((n+(1<<20)-1)>>20 for n in sizes),efi_blocks=sum((n+(4<<20)-1)>>22 for n in sizes),
          reserved=rounded+(260<<20),total=rounded+(260<<20)+(4<<30),submap=rounded+(260<<20)+unit,
          table=4<<20,volatile_pool=256<<20,system_segments=len(rows[0]['pieces']),os_segments=len(rows[1]['pieces']))
info['remaining']=info['pool_bytes']-info['total']
assert info['remaining']>4<<20
print(info)
write('memory.json',info)
