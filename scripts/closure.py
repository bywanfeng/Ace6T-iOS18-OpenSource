"""Compile-only public XNU dependency study. Unresolved platform providers are never replaced."""
from pathlib import Path as P
import os,sys,subprocess as sp,json,hashlib,re
os.chdir(P(__file__).resolve().parents[1])
if not __debug__:raise SystemExit('assertions required')
d=P('builds/closure').resolve()
d.mkdir(exist_ok=True,parents=True)
base=P('work/xnu-build').resolve()
x=base/'build'
def load(p):return json.loads(P(p).read_text())
def sha(p):return hashlib.sha256(P(p).read_bytes()).hexdigest()
def shell(*a):return sp.check_output(a,text=True).strip()
source='osfmk/arm/pmap/pmap.c'
ref=P('work/ios18/xnu')/source
assert shell('git','-C','work/ios18/xnu','rev-parse','HEAD')=='43a90889846e00bfb5cf1d255cdc0a701a1e05a4'
assert not shell('git','-C','work/ios18/xnu','status','--porcelain','--',source)
inc=P('src/diagnostic-headers').resolve()
for api in ['sart','uat']:
 text=(inc/('arm64/ppl/'+api+'.h')).read_text()
 assert not any(c in text for c in '{}') and 'extern void '+api+'_bootstrap(void);' in text
summaries={}
for board,suffix in [('BCM2837','-bcm'),('T8112',''),('VMAPPLE','-vmapple'),('BCM2837','-release')]:
 release=suffix=='-release'
 config='RELEASE' if release else 'DEVELOPMENT'
 if release:suffix='-bcm'
 build=x/'release-trial/build' if release else x
 bc=build/('obj'+suffix)/(config+'_ARM64_'+board)
 [a]=[a for name,status,a in load(build/('machine'+suffix)/'commands.json') if name==source and status=='failed']
 assert a[0]=='/Library/Developer/CommandLineTools/usr/bin/clang' and sha(a[2])==sha(ref) and a[3]=='-o' and ('ARM64_BOARD_CONFIG_'+board) in a
 assert not any(k.startswith(('-M','@','-load','-plugin')) for k in a)
 lane=board+('-RELEASE' if release else '')
 out=d/lane;out.mkdir(exist_ok=True)
 a[4]=str(out/'pmap.o');a+=['-idirafter',str(inc)]
 (out/'command.json').write_text(json.dumps(a,indent=2)+'\n')
 with (out/'compile.log').open('w') as f:
  r=sp.run(a,cwd=bc/'osfmk'/config,stdout=f,stderr=sp.STDOUT)
 errors=[l.split('pmap.c:')[-1] for l in (out/'compile.log').read_text().splitlines() if ' error:' in l]
 stats=dict(original_source_sha256=sha(ref),compile_exit=r.returncode,errors=errors,bootable=False)
 if not r.returncode:
  imports=set(shell('nm','-u',out/'pmap.o').splitlines())
  requires={'_uat_bootstrap','_sart_bootstrap'}
  assert requires<=imports
  defs={l.split()[-1] for l in shell('nm','-gU',out/'pmap.o').splitlines() if l.strip()}
  missing=set((build/('audit'+suffix)/'supplemented.missing.txt').read_text().splitlines())
  stats.update(object_sha256=sha(out/'pmap.o'),external_references=len(imports),unresolved_bootstraps=sorted(imports&requires),
    source_name_intersection_only=sorted(missing&defs))
  (out/'imports.txt').write_text('\n'.join(sorted(imports))+'\n')
 summaries[lane]=stats
 print(lane,r.returncode,errors[:3],len(stats.get('source_name_intersection_only',[])))
P('reports/closure.json').write_text(json.dumps(dict(scope='Dependency analysis only. Declarations are inferred. Original checks and both unimplemented bootstrap references retained. No object used for deployment.',results=summaries),indent=2)+'\n')
