"""Trace actual referencing objects and likely source owners. Does not link any reference object."""
import os, json, subprocess as sp, hashlib, re
from pathlib import Path as P
os.chdir(P(__file__).resolve().parents[1])
if not __debug__:raise SystemExit('assertions required')
x=P('work/xnu-build/build')
def sha(p):return hashlib.sha256(P(p).read_bytes()).hexdigest()
def read(p):return json.loads(P(p).read_text())
def parse(l):
 chunks=re.split(r'^  "([^"]+)", referenced from:\s*\n',P(l).read_text(),flags=re.M)
 rows=dict(zip(chunks[1::2],chunks[2::2]))
 exported={k for k,v in rows.items() if v.strip().startswith('-exported_symbol') and ' in ' not in v}
 return sorted(exported),{k:sorted(set(re.findall(r' in ([^ \n]+\.(?:o|cpo))\b',v))) for k,v in rows.items() if k not in exported}
def defs(p):
 return {l.split()[-1] for l in sp.check_output(['nm','-gU',p],text=True).splitlines() if l.strip()}
d=P('builds/closure/BCM2837-RELEASE')
st=P('builds/iokit/bcm4k-compact-release')
o0,c0=parse(d/'attempt-0.log')
o1,c1=parse(d/'attempt-1.log')
o2,c2=parse(st/'three.strict.log')
assert (o1,set(c1))==(o2,set(c2)) and (len(o0),len(c0),len(o1),len(c1))==(154,191,149,71)
assert set(c1)-set(c0)=={'_sart_bootstrap','_uat_bootstrap','_ptep_get_iommu','_CleanPoC_DcacheRegion_Force_nopreempt_nohid'}
catalog={}
for module in ('status','vm_shared_region','vm_shared_region_pager','sysctl'):
 samples=[x/('four-checks/'+board+'-'+module+'.o') for board in ('VMAPPLE','T8112')]
 both=defs(samples[0])&defs(samples[1])
 catalog[module]=sorted(set(c1)&both)
seen=set().union(*catalog.values())
other=sorted(set(c1)-seen)
summary=dict(scope='BCM2837 RELEASE dependency study. Matching names in two separate DEVELOPMENT controls are leads only. No foreign objects linked.',
 with_inferred_declarations=True,full_kernel=False,original=dict(export_only=len(o0),object_refs=len(c0)),
 current=dict(export_only=len(o1),object_refs=len(c1)), object_ref_delta=dict(added=sorted(set(c1)-set(c0)),removed=sorted(set(c0)-set(c1))),
 candidate_modules=catalog,matched_names=len(seen),other_object_refs=other,requesters=c2,unmet_exports=o2,
 hashes={str(f):sha(f) for f in (d/'attempt-0.log',d/'attempt-1.log',st/'three.strict.log',d/'pmap.o',st/'three-volumes.o')})
P('reports/link-ledger.json').write_text(json.dumps(summary,indent=2)+'\n')
print('BCM RELEASE',summary['current'],'candidate owners',{k:len(v) for k,v in catalog.items()})
print('Remaining',len(other),other)
print('New',summary['object_ref_delta']['added'])
