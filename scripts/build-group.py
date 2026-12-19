"""Compile a passive three-volume worker with the existing RELEASE recipe. No firmware or device I/O."""
import subprocess as sp, hashlib, json, re, sys, os
from pathlib import Path as P
from macho_methods import dispatch
os.chdir(P(__file__).resolve().parents[1])
os.umask(0o077)
if not __debug__:raise SystemExit('assertions required')
root=P.cwd()
d=P('builds/volumes');d.mkdir(exist_ok=True,parents=True)
base=P('builds/iokit/bcm4k-compact-release')
trial=P('work/xnu-build/build/release-trial/build')
control=json.loads(P('reports/storage-4k-compact-release.json').read_text())
def sha(p):return hashlib.sha256(P(p).read_bytes()).hexdigest()
def txt(*args):return sp.check_output(args,text=True)
def write(p,x):P(p).write_text(json.dumps(x,indent=2)+'\n')
expected={
 'src/iokit/PlrReadOnly.cpp':('989e243d28004a96be0c801d7c0f3ff48c7b2f6f78df09fff0f5c589b25dc830','ReadOnlyBody.inc','plr_publish_pair'),
 'work/data-seed/driver/PlrVolatileData.cpp':('e615d868283583fb06b103a05d7a6532c6982fbb23e15e9ccd284ef8cc75a3d7','DataBody.inc','plr_publish_volatile_data')}
for src,(h,dest,tail) in expected.items():
 assert sha(src)==h
 text=P(src).read_text(); marker='\nIOReturn '+tail+'('
 assert text.count(marker)==1
 s=text[:text.index(marker)]
 assert 'OSDefineMetaClassAndStructors' in s and 'registerService(' not in s and 'bool start(' in s
 (d/dest).write_text(s)
v=P('work/board/ramroot/host/vendor')
assert sha(v/'ShengUfs/RootPublication.h')=='3c289b44f4d7c082b3f214eda2d4225f53860dd007f4a89402bdc910f268aeda'
assert sha(base/'used.json')==control['record_sha256']
db=json.loads((base/'used.json').read_text())
for job in db:
 src=P(job['file'])
 assert sha(src)==job['source_sha256'] and sha(base/(src.stem+'.o'))==job['object_sha256']
cfg=db[1];args=cfg['arguments']
assert args[0]=='/Library/Developer/CommandLineTools/usr/bin/clang' and cfg['file']=='src/iokit/PlrReadOnly.cpp'
assert args.count('-o')==1 and not any(a.startswith(('@','-load','-plugin')) for a in args)
assert all(re.fullmatch(r'-(clang-vendor-feature=[+][A-Za-z0-9]+|fno-odr-hash-protocols)',args[i+1]) for i,t in enumerate(args) if t=='-Xclang')
args[args.index(str((root/cfg['file'])))]=str(root/'src/volumes/Group.cpp')
args[args.index('-o')+1]=str(root/d/'Group.o')
args +=['-I'+str(p.resolve()) for p in (d,P('src/staging'),v/'ShengUfs')]+['-Werror']
write(d/'compile.json',dict(directory=cfg['directory'],arguments=args))
with (d/'compile.log').open('w') as f:
 run=sp.run(args,cwd=cfg['directory'],stdout=f,stderr=sp.STDOUT)
if run.returncode:sys.exit((d/'compile.log').read_text()[:3000])
ref=dispatch(base/'IOBlockStorageDevice.o','__ZTV20IOBlockStorageDevice')
for s in ('__ZTV11PlrReadOnly','__ZTV15PlrVolatileData'):
 m=dispatch(d/'Group.o',s)
 assert len(ref)==190 and [v for n,v in m]==[v for n,v in ref] and not any('pure_virtual' in n for n,v in m)
ld=['ld','-r','-arch','arm64e','-platform_version','ios','18.6','18.6']
sp.run(ld+['-o',d/'group-volumes.o',d/'Group.o']+[base/(P(rec['file']).stem+'.o') for rec in db[3:]],check=True)
obj=d/'group-volumes.o'
defined=txt('nm','-gU',obj)
assert 'plr_publish_group' in defined and 'plr_publish_pair' not in defined and 'plr_publish_volatile_data' not in defined
imports=txt('nm','-u',obj)
(d/'imports.txt').write_text(imports)
assert not re.search('ufs|nvram|gpt|paniclog|flash|/dev/|fastboot|efi_|mount|blkdev|vn_rdwr|vnode|plr|vr_|zstd',imports,re.I)
a=trial/'audit-bcm'
pmap=P('builds/closure/BCM2837-RELEASE/pmap.o')
assert sha(pmap)==control['compile_only_pmap']
ex=[str(p.resolve()) for p in (pmap,base/'IOBlockStorageDevice.o',obj)]
alias=trial/'obj-bcm/RELEASE_ARM64_BCM2837/all-alias.exp'
with (d/'partial.log').open('w') as f:
 sp.run(ld+['-alias_list',alias,'-filelist',a/'partial.filelist',*ex,'-o',d/'group.o'],stderr=f,check=True)
undefined=txt('nm','-u',d/'group.o')
(d/'partial.undefined').write_text(undefined)
extra=set(undefined.splitlines())-set((base/'three.undefined').read_text().splitlines())
cmd=json.loads((a/'supplemented.args.json').read_text())
assert cmd[0]=='/Library/Developer/CommandLineTools/usr/bin/clang++' and cmd.count('-o')==1
assert not any(t.startswith(('@','-load','-plugin','-Xclang')) or 'undefined' in t for t in cmd)
cmd[cmd.index('-o')+1]=str(root/d/'probe')
run=sp.run(cmd+ex,stdout=sp.PIPE,stderr=sp.STDOUT,text=True)
(d/'strict.log').write_text(run.stdout)
def missing(txt):return set(re.findall(r'^  "([^"]+)", referenced from:',txt,re.M))
baseline=missing((base/'three.strict.log').read_text());now=missing(run.stdout)
assert run.returncode and 'duplicate symbol' not in run.stdout and len(baseline)==220 and now
print('partial additions',sorted(extra),'strict additions',sorted(now-baseline),'strict removed',sorted(baseline-now))
tracked=[P(p) for p in expected]+list(P('src/volumes').glob('*'))+[P('src/staging/PlrReceive.hpp'),v/'ShengUfs/RootPublication.h',P('scripts/build-group.py'),base/'used.json']+[d/p for p in ['Group.o','group-volumes.o','group.o','compile.json','strict.log','imports.txt','DataBody.inc','ReadOnlyBody.inc']]
write('reports/group-link.json',dict(scope='Passive worker. 4K RELEASE object comparison only. No board provider, real media or boot.',
 bootable=False,profile='BCM2837 RELEASE 22G100 compact',method_slots_each=len(ref),imports=len(imports.splitlines()),
 strict_missing=len(now),new_missing=sorted(now-baseline),removed=sorted(baseline-now),new_partial=sorted(extra),
 slot_order=['SystemOS','Data','OS'],sha256={str(p):sha(p) for p in sorted(tracked)}))
assert not extra and now==baseline
print('PASS grouped arm64e object. Strict kernel link remains incomplete:',len(now))
