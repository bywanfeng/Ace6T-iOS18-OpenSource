"""Read-only comparison with a pinned storage family and the actual D64AP fileset."""
import os, sys, struct, hashlib, json, re, subprocess as sp, runpy
from pathlib import Path as P
os.chdir(P(__file__).resolve().parents[1])
if not __debug__: raise SystemExit('use normal Python')
sys.dont_write_bytecode=True
def git(p,*args): return sp.check_output(['git','-C',p,*args],text=True).strip()
def check(p,rev,f):
 assert git(p,'rev-parse','HEAD')==rev and not git(p,'status','--porcelain','--',f)
pre=P('work/ios18/XnuPrelink-34c8064')
nuwa=P('work/ios18/nuwa-locked')
check(pre,'34c80648e10bb08c13c44502e165fab37342049f','kc_image.py')
check(nuwa,'d82fc195e22df547770e56ae16648db91c1be429','scripts/extract-ios18-abi.py')
sys.path.insert(0,str(pre))
import kc_image as kc
find=runpy.run_path(str(nuwa/'scripts/extract-ios18-abi.py'))['find_vtables']
def sha(blob): return hashlib.sha256(blob).hexdigest()
from macho_methods import dispatch
dest=P('builds/iokit')
a=dispatch(dest/'reference.o','__ZTV20IOBlockStorageDevice')
b=dispatch(dest/'PlrReadOnly.o','__ZTV11PlrReadOnly')
print('object slots',len(a),len(b),'pure',sum('pure_virtual' in n for n,s in a),'differences',[(i,a[i],b[i]) for i in range(len(a)) if a[i][1]!=b[i][1]][:2])
raw=P('packages/ipsw/22G100/kernelcache.decompressed').read_bytes()
assert sha(raw)=='56e7a9225d005eeccdde24de07a692b288e51b85de5e9525e2dcd2b8aa8af74d'
top=kc.Image(raw);fixups=top.fixups()
images={n:kc.Image(raw,pos) for n,(_,pos) in top.entries.items()}
assert len(images)==244
family=images['com.apple.iokit.IOStorageFamily']
execs=[(s['va'],s['va']+s['filesize']) for img in images.values() for s in img.segments if s['name'] in ('__TEXT_EXEC','__TEXT_BOOT_EXEC','__TEXT') and s['filesize']]
tables=find(raw,top,family,fixups,execs)
def compare(t):
 at=int(t['vptr'],16)
 return [i for i,(_,sig) in enumerate(a) if fixups.get(at+8*i,(None,))[1:]!=sig]
print('tables',[(t['slot_count'],len(compare(t))) for t in tables if t['slot_count']>140])
near=min(tables,key=lambda t:len(compare(t)))
print('closest',near['slot_count'],compare(near)[:18])
print('symbols family',len(family.symbols()),'kernel',len(images['com.apple.kernel'].symbols()))
candidates=[t for t in tables if t['slot_count']==len(a) and not compare(t)]
pure=[i for i,(name,s) in enumerate(a) if name=='___cxa_pure_virtual']
def pure_count(t):
 return len({fixups[int(t['vptr'],16)+8*i][0] for i in pure})
assert len(a)==len(b)==190 and len(pure)==14 and [x[1] for x in a]==[x[1] for x in b]
assert not any('pure_virtual' in m for m,_ in b)
assert len(candidates)==2 and sorted(map(pure_count,candidates))==[1,14]
[abstract]=[c for c in candidates if pure_count(c)==1]
at=int(abstract['vptr'],16)
assert [i for i in range(len(a)) if fixups[at+8*i][0]==fixups[at+8*pure[0]][0]]==pure
dw=sp.check_output(['xcrun','dwarfdump','--name=IOBlockStorageDevice','--show-children',dest/'reference.o'],text=True)
size=int(re.search(r'DW_AT_name\s+\("IOBlockStorageDevice"\)[\s\S]{0,200}?DW_AT_byte_size\s+\((0x[0-9a-f]+)\)',dw)[1],16)
assert size==144
def names(path):return set((dest/path).read_text().splitlines())
before=names('baseline.undefined');after=names('matched.undefined');deps=names('undefined.txt')
assert deps and before and not (after-before) and not (deps&after)
forbidden=re.compile('ufs|nvram|vnode|gpt|paniclog|/dev/|fastboot|efi_|mount|blkdev|vn_rdwr|physmap|mapperdevice',re.I)
assert not [n for n in deps if forbidden.search(n)]
def globals_of(path):
 return {line.split()[-1] for line in sp.check_output(['nm','-gU',dest/path],text=True).splitlines() if line.strip()}
from_xnu=deps&globals_of('baseline.o')
from_public=deps&globals_of('reference.o')
assert from_xnu|from_public==deps and not (from_xnu&from_public)
report=dict(scope='Offline source linkage and method signature comparison only. No binary binding or hardware test.',
 storage_revision='1b96f8f04b9dff4dc0277ac43625bf694e62c5aa',kernelcache_sha256=sha(raw),
 reference_class_bytes=size, slots=len(a), matching_tables=len(candidates),
 pure_indices=pure, repeated_targets=[pure_count(t) for t in candidates], unique_abstract_pattern=True,
 overrides=[dict(slot=i,source=n,driver=m) for i,((n,_),(m,_)) in enumerate(zip(a,b)) if n!=m],
 signatures_equal=len(b), arm64e_ios='18.6', inputs=len(P('work/xnu-build/build/audit/partial.filelist').read_text().splitlines()),
 source_imports=len(deps), resolved_xnu=len(from_xnu),resolved_reference=len(from_public),
 unresolved_base=len(before),unresolved_combined=len(after),additional_unresolved=sorted(after-before),
 import_filter=forbidden.pattern,hardware=False, linked_executable=False,
 sha256={f:sha((dest/f).read_bytes()) for f in ('reference.o','PlrReadOnly.o','plr-source.o','baseline.o','matched.o','undefined.txt','matched.undefined')})
P('reports/storage-abi.json').write_text(json.dumps(report,indent=2)+'\n')
print('PASS',len(a),'dispatch signatures, unique abstract pattern,',len(from_xnu),'XNU +',len(from_public),'public storage definitions,',len(after),'unresolved in partial control')
