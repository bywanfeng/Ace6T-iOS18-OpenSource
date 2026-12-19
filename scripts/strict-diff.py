"""Strict link difference on a matching control only. No executable is accepted."""
from pathlib import Path as P
import re,json,subprocess as sp,os,sys
os.chdir(P(__file__).resolve().parents[1])
if not __debug__:raise SystemExit('use assertions')
def compare(name,folder,item,extra):
 t=P('builds/closure')/name
 t.mkdir(exist_ok=True,parents=True)
 args=json.loads((folder/(item+'.args.json')).read_text())
 assert args[0]=='/Library/Developer/CommandLineTools/usr/bin/clang++' and args.count('-o')==1
 assert '-Wl,-kernel' in args and not any(a.startswith(('@','-load','-plugin','-Xclang')) or 'undefined' in a for a in args)
 observed=[]
 for ix,add in enumerate([[],extra]):
  args[args.index('-o')+1]=str((t/('link-'+str(ix)+'.test')).resolve())
  r=sp.run(args+[str(p.resolve()) for p in add],stdout=sp.PIPE,stderr=sp.STDOUT,text=True)
  (t/('attempt-'+str(ix)+'.log')).write_text(r.stdout)
  refs=set(re.findall('^  "([^"]+)", referenced from:',r.stdout,re.M))
  assert r.returncode and refs and 'Undefined symbols for architecture arm64e' in r.stdout
  observed.append(refs)
 start,end=observed
 assert {'_sart_bootstrap','_uat_bootstrap'}<=end
 assert not (start&{'_sart_bootstrap','_uat_bootstrap'})
 state=dict(scope='Link diagnostics. Inferred declarations, no replacement implementations or device code.',before=len(start),after=len(end),remaining=sorted(end),added=sorted(end-start),resolved=sorted(start-end),executable=False)
 (t/'delta.json').write_text(json.dumps(state,indent=2)+'\n')
 print(name,'strict',len(start),'->',len(end),'unresolved',sorted(end)[:22])
base=P('work/xnu-build/build')
compare('VMAPPLE',base/'audit-vmapple','supplemented',[P('builds/closure/VMAPPLE/pmap.o')])
if not json.loads(P('reports/closure.json').read_text())['results']['BCM2837-RELEASE']['compile_exit']:
 compare('BCM2837-RELEASE',base/'release-trial/build/audit-bcm','supplemented',[P('builds/closure/BCM2837-RELEASE/pmap.o')])
