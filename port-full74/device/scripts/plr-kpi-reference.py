"""Retain real exported XNU entry points in the independent LTO comparison."""
import fnmatch,hashlib,json,shlex,subprocess as sp,sys
from pathlib import Path
base=Path(sys.argv[1]).resolve()
obj=base/'obj/RELEASE_ARM64_BCM2837'
def args(path):return shlex.split(path.read_text().strip('\0\n '))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
flags=args(obj/'.LDFLAGS')
archives=args(obj/'mach.release.bcm2837.link/mach.release.bcm2837.linkarchives')
assert flags[0]=='/Library/Developer/CommandLineTools/usr/bin/clang++' and flags[-1]=='-lcc_kext'
assert '-Wl,-dead_strip,-no_dead_strip_inits_and_terms' in flags
nonlto=(obj/'nonltolink.filelist').read_text().splitlines()
inputs=[*(obj/name for name in nonlto),obj/'justlto.o',base.parents[2]/'.cache/fakeroot/usr/local/lib/kernel/libfirehose_kernel.a']
names={v for v in sp.check_output(['xcrun','nm','-gUj',*inputs],text=True).splitlines() if v.startswith('_') and ' ' not in v}
for line in (obj/'all-alias.exp').read_text().splitlines():
    parts=line.split('#')[0].split()
    if len(parts)==2 and parts[0] in names:names.add(parts[1])
symbols=[v.split('#')[0].strip() for v in (obj/'all-kpi.exp').read_text().splitlines() if v.split('#')[0].strip()]
assert all(v.startswith('_') and ' ' not in v for v in symbols)
keep=sorted({v for v in symbols if v in names or ('*' in v and fnmatch.filter(names,v))})
missing=sorted(set(symbols)-set(keep))
exports=base/'public-kpi.exp'
exports.write_text(''.join(v+'\n' for v in keep))
out=base/'mach.release.bcm2837.public.noctf'
argv=[*flags[:-1],'-Wl,-exported_symbols_list,'+str(exports),'-filelist','nonltolink.filelist','justlto.o','-o',str(out),flags[-1],*archives]
sp.run(argv,cwd=obj,check=True)
assert not sp.check_output(['nm','-uj',out]).strip()
print(len(keep),'real forced exports,',len(missing),'unavailable in comparison objects')
(base/'comparison.json').write_text(json.dumps(dict(exports=len(keep),absent=missing,sha256=sha(out),lto=sha(obj/'justlto.o'),args=argv),indent=2)+'\n')
