"""Board archive support. Never read compiler flags or objects from a different kernel."""
from pathlib import Path as P
import hashlib, json, os, subprocess as sp, sys
from kernel_target import check_object,TRIPLE
if not __debug__ or TRIPLE!='arm64e-apple-ios18.6': raise SystemExit('PLR110 needs assertions and the 22G100 target')
tree=P(__file__).resolve().parents[1]
project=P(os.environ['PLR_PROJECT_ROOT'])
kit=tree/'kits/plr110'
kernel=tree/'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837'
sys.path.insert(0,str(project/'scripts'))
from macho_methods import dispatch
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def output(*args):return sp.check_output(args,text=True).strip()
def write(path,obj):path.write_text(json.dumps(obj,indent=2)+'\n')
def late_object(src,dst,out):
    """Keep a component's C++ constructor for explicit registration after mount."""
    tmp=out/(dst.stem+'.late.o')
    tool=P.home()/'Library/Android/sdk/ndk/30.0.16248370/toolchains/llvm/prebuilt/darwin-x86_64/bin/llvm-objcopy'
    init='__GLOBAL__sub_I_'+src.name
    sp.run([tool,'--remove-section=__DATA,__mod_init_func','--globalize-symbol='+init,dst,tmp],check=True)
    assert init in output('nm','-gUj',tmp).splitlines() and '__mod_init_func' not in output('otool','-l',tmp)
    check_object(tmp.read_bytes(),src.name)
    return tmp
class BoardArchive:
    def __init__(self,name,tag):
        self.name=name
        self.out=tree/'build'/tag
        self.out.mkdir(exist_ok=True,parents=True)
        self.records=[]
        self.objects=[]
        self.includes=[self.out,tree/'build/storage-abi/include',tree/'.cache/xnu-work/osfmk',kit]
    def compile(self,src,extra=(),late=False,assembly_adapter=None,recipe=None):
        rec=kernel/(recipe if recipe is not None else ('osfmk/DEVELOPMENT/arm_vm_init.o.json' if src.suffix=='.c' else 'iokit/DEVELOPMENT/IOPlatformExpert.cpo.json'))
        cfg=json.loads(rec.read_text().strip().rstrip(','))
        dst=self.out/(src.stem+'.o')
        args=cfg['arguments']
        assert args.count(cfg['file'])==args.count('-o')==1 and P(cfg['directory'])==rec.parent
        assert 'ARM64_BOARD_CONFIG_BCM2837' in args and '--target=arm64e-apple-ios18.6.0' in args
        assert not any(a.startswith(('-M','@','-load','-plugin')) for a in args)
        args[args.index(cfg['file'])]=str(src)
        args[args.index('-o')+1]=str(dst)
        args=[v for v in args if not v.startswith('-W')]
        args+=['-I'+str(d) for d in self.includes]+['-Wall','-Wextra','-Wno-unused-parameter','-Wno-deprecated-declarations','-Wno-deprecated-enum-enum-conversion',*extra]
        if assembly_adapter is None:
            sp.run(args,cwd=rec.parent,check=True)
        else:
            asm=dst.with_suffix('.s')
            generate=args.copy()
            generate[generate.index('-c')]='-S'
            generate[generate.index('-o')+1]=str(asm)
            sp.run(generate,cwd=rec.parent,check=True)
            asm.write_text(assembly_adapter(asm.read_text()))
            sp.run(['xcrun','clang','-target',TRIPLE,'-mkernel','-isysroot','/','-c',asm,'-o',dst],check=True)
        check_object(dst.read_bytes(),src.name)
        if late:
            dst=late_object(src,dst,self.out)
        self.records.append(dict(source=str(src),sha256=sha(src),recipe=str(rec),record_sha256=sha(rec),args=args,late=late))
        self.objects.append(dst)
        return dst
    def archive(self,**checks):
        dst=self.out/('lib'+self.name+'.a')
        tmp=dst.with_suffix('.new.a')
        tmp.unlink(missing_ok=True)
        assert len(set(self.objects))==len(self.objects)
        for obj in self.objects:
            check_object(obj.read_bytes(),obj.name)
            import struct
            assert struct.unpack_from('<I',obj.read_bytes(),8)[0]==0xc0000002, obj
        sp.run(['xcrun','ar','rcs',tmp,*self.objects],check=True)
        assert [n for n in output('ar','-t',tmp).splitlines() if n not in ('__.SYMDEF SORTED','__.SYMDEF')]==[f.name for f in self.objects]
        tmp.replace(dst)
        write(self.out/'build.json',dict(archive=sha(dst),target=TRIPLE,records=self.records,objects={p.name:sha(p) for p in self.objects},checks=checks))
        print(self.name,len(self.objects),'members',sha(dst))
