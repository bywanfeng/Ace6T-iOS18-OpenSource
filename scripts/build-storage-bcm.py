"""Use a real XNU 4 KiB build's generated compile records. No boot or device access."""
import json, os, subprocess as sp, hashlib, re, sys, struct
from pathlib import Path as P
os.chdir(P(__file__).resolve().parents[1])
if not __debug__:raise SystemExit('assertions required')
root=P.cwd()
assert sys.argv[1:] in ([],['--compact'],['--compact','--release'])
release='--release' in sys.argv
suffix='-compact-release' if release else '-compact' if len(sys.argv)>1 else ''
config='RELEASE' if release else 'DEVELOPMENT'
trial=P('work/xnu-build/build/release-trial' if release else 'work/xnu-build')
d=P('builds/iokit/bcm4k'+suffix).resolve()
plan_file=P('builds/ramroot/compact/plans.c' if suffix else 'builds/ramroot/plans.c')
d.mkdir(parents=True,exist_ok=True)
obj=(trial/'build/obj-bcm'/(config+'_ARM64_BCM2837')).resolve()
def sha(p):return hashlib.sha256(P(p).read_bytes()).hexdigest()
def txt(cmd):return sp.check_output(cmd,text=True).strip()
def require(p):assert P(p).is_file(),p
rec=[obj/'osfmk'/config/'arm_vm_init.o.json',obj/'iokit'/config/'IOPlatformExpert.cpo.json']
assym=(obj/'osfmk'/config/'assym.s').read_text()
for key,value in [('PGBYTES',4096),('PGSHIFT',12),('BOOTSTRAP_TABLE_BYTES',139264)]:
 assert re.search(r'\b'+key+r'\b\s+\$?'+str(value)+r'\b',assym),key
sdk=P('work/root-src/storage-abi')
vr=P('work/board/ramroot/host/vendor/VerifiedRoot')
storage=P('work/root-src/IOStorageFamily')
drv=P('work/data-seed/driver')
assert txt(['git','-C',storage,'rev-parse','HEAD'])=='1b96f8f04b9dff4dc0277ac43625bf694e62c5aa'
assert txt(['git','hash-object','work/root-src/zstddeclib.c'])=='8519f766d715afc354e52018b6caed0a32406df9'
jobs=[storage/'IOBlockStorageDevice.cpp',P('src/iokit/PlrReadOnly.cpp'),drv/'PlrVolatileData.cpp',P('src/ramroot/plr.c'),P('src/ramroot/decoder.c'),plan_file,vr/'verified_root.c',P('work/board/ramroot/VerifiedRoot/adapters/xnu_crypto.c')]
out=[];db=[]
for src in jobs:
 require(src)
 r=rec[src.suffix=='.cpp']
 cfg=json.loads(r.read_text().strip().rstrip(','))
 path=d/(src.stem+'.o')
 a=cfg['arguments']
 assert a[0]=='/Library/Developer/CommandLineTools/usr/bin/clang' and a.count(cfg['file'])==a.count('-o')==1
 assert 'ARM64_BOARD_CONFIG_BCM2837' in a and 'arm64e' in a and '--target=arm64e-apple-ios18.6.0' in a
 assert P(cfg['directory'])==r.parent and not any(k.startswith(('-M','@','-load','-plugin')) for k in a)
 a[a.index(cfg['file'])]=str(src.resolve());a[a.index('-o')+1]=str(path)
 a=[k for k in a if not k.startswith('-W')]
 a+=['-I'+str(p.resolve()) for p in [sdk/'include',vr,vr.parent/'RamBlock',P('src/ramroot'),P('work/root-src'),P('src/iokit'),drv,trial/'source/xnu-bcm/osfmk']]
 a+=['-Wall','-Wextra','-Wno-unused-parameter','-Wno-deprecated-declarations','-Wno-deprecated-enum-enum-conversion']
 log=d/(src.stem+'.log')
 with log.open('w') as f:
  job=sp.run(a,cwd=r.parent,stdout=f,stderr=sp.STDOUT)
 if job.returncode:
  print(log.read_text()[:1950]);raise SystemExit('failed '+str(src))
 print(src,sha(path)[:10],len(log.read_text().splitlines()),'lines of diagnostics',flush=True)
 out.append(path);db.append(dict(directory=str(r.parent),file=str(src),arguments=a,source_sha256=sha(src),object_sha256=sha(path)))
(d/'used.json').write_text(json.dumps(db,indent=2)+'\n')
ld=['ld','-r','-arch','arm64e','-platform_version','ios','18.6','18.6']
sp.run([*ld,'-o',d/'three-volumes.o',*out[1:]],check=True)
deps=set(txt(['nm','-u',d/'three-volumes.o']).splitlines())
assert not [name for name in deps if re.search('ufs|nvram|gpt|fastboot|blkdev|vnode|efi_|mount|/dev/',name,re.I)]
assert not [name for name in deps if re.search('plr|vr_|zstd',name,re.I)]
def checkobj(path):
 data=path.read_bytes()
 magic,cpu,sub,kind,n=struct.unpack_from('<5I',data)
 assert (magic,cpu,sub&255,kind)==(0xfeedfacf,0x100000c,2,1)
 pos=32;v=False
 for i in range(n):
  cmd,sz=struct.unpack_from('<II',data,pos)
  if cmd==0x32:
   assert struct.unpack_from('<II',data,pos+8)==(2,0x120600)
   v=True
  pos+=sz
 assert v
for f in [*out,d/'three-volumes.o']:checkobj(f)
(d/'imports.txt').write_text('\n'.join(sorted(deps))+'\n')
report=dict(profile='BCM2837 4K control only',machine='arm64e',platform='iOS 18.6',page=4096,bootstrap_pages=34,inputs=[str(p) for p in jobs],imports=len(deps),file_sha256=sha(d/'three-volumes.o'),record_sha256=sha(d/'used.json'),bootable=False)
print('PASS',len(out)-1,'combined objects',len(deps),'imports')
# Compare every virtual method to the matching original donor via the reference.
from macho_methods import dispatch as slots
orig=slots(P('builds/iokit/reference.o'),'__ZTV20IOBlockStorageDevice')
assert len(orig)==190 and json.loads(P('reports/storage-abi.json').read_text())['sha256']['reference.o']==sha('builds/iokit/reference.o')
for f,sym in zip(out[:3],['__ZTV20IOBlockStorageDevice','__ZTV11PlrReadOnly','__ZTV15PlrVolatileData']):
 methods=slots(f,sym)
 assert [a for _,a in methods]==[a for _,a in orig],f
 if f!=out[0]: assert not any('pure_virtual' in n for n,_ in methods)
report['method_signatures_each']=len(orig)
x=trial/'build/audit-bcm'
probe=[]
if release:
 probe=[P('builds/closure/BCM2837-RELEASE/pmap.o').resolve()]
 assert sha(probe[0])==json.loads(P('reports/closure.json').read_text())['results']['BCM2837-RELEASE']['object_sha256']
 report['compile_only_pmap']=sha(probe[0])
report['config']=config
report['partial_inputs']=len((x/'partial.filelist').read_text().strip().splitlines())
gaps=[];strict=[]
for lane,extra in [('bare',[]),('three',[out[0],d/'three-volumes.o'])]:
 extra=probe+extra
 with (d/(lane+'.link.log')).open('w') as f:
  sp.run([*ld,'-alias_list',obj/'all-alias.exp','-filelist',x/'partial.filelist',*extra,'-o',d/(lane+'.o')],check=True,stderr=f)
 nm=set(txt(['nm','-u',d/(lane+'.o')]).splitlines())
 gaps.append(nm)
 (d/(lane+'.undefined')).write_text('\n'.join(sorted(nm))+'\n')
 # Compare unresolved sets, with the SDK support libraries in the actual XNU link command.
 args=json.loads((x/'supplemented.args.json').read_text())
 assert args[0]=='/Library/Developer/CommandLineTools/usr/bin/clang++' and args.count('-o')==1
 assert all(not a.startswith(('@','-load','-plugin','-Xclang')) for a in args)
 args[args.index('-o')+1]=str(d/(lane+'.link-test'))
 run=sp.run(args+[str(p) for p in extra],stdout=sp.PIPE,stderr=sp.STDOUT,text=True)
 (d/(lane+'.strict.log')).write_text(run.stdout)
 missing=set(re.findall('^  "([^"]+)", referenced from:',run.stdout,re.M))
 assert (not run.returncode and not missing) or (run.returncode and missing)
 strict.append(missing)
 chunks=re.split(r'^  "([^"]+)", referenced from:\s*\n',run.stdout,flags=re.M)
 diag=dict(zip(chunks[1::2],chunks[2::2]))
 exported={k for k,v in diag.items() if v.strip().startswith('-exported_symbol') and ' in ' not in v}
 assert set(diag)==missing
 if release:assert {'_sart_bootstrap','_uat_bootstrap','_ptep_get_iommu'}<=missing-exported
 report[lane+'_strict_split']=dict(export_only=len(exported),objects=len(missing-exported))
assert report['bare_strict_split']==report['three_strict_split']
assert gaps[0]==gaps[1] and strict[0]==strict[1] and not deps&gaps[1]
report.update(partial_missing=len(gaps[1]),strict_missing=len(strict[1]),new_missing=0,link_control_unchanged=True,
 combined_sha256=sha(d/'three.o'),warnings_zstd=(d/'decoder.log').read_text().count('warning:'),strict_link_ok=not strict[1])
P('reports/storage-4k'+suffix+'.json').write_text(json.dumps(report,indent=2)+'\n')
print('4K PASS. Partial / strict gaps',len(gaps[1]),len(strict[1]),'before and after, no additional missing symbols.')
