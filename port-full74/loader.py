"""Exercise the real DarwinBoot parsers and placement math with local build outputs. No EFI services."""
from pathlib import Path as P
import ast,ctypes as C,json,struct,sys,subprocess as sp,hashlib,tempfile
if not __debug__:raise SystemExit("Assertions required")
p=P(__file__).resolve().parent
root=p.parent
def read(f):return json.loads(f.read_text())
def sha(f):return hashlib.sha256(f.read_bytes()).hexdigest()
db=root/'work/board/pinned/DarwinBoot'
driver=db/'DarwinBootPkg/Driver'
pin='98f528dd3c367c22de8635254494b52a0d67e343'
assert sp.check_output(['git','-C',db,'rev-parse','HEAD'],text=True).strip()==pin
assert not sp.check_output(['git','-C',db,'status','--porcelain','--','Test','DarwinBootPkg/Driver'])
cache=read(p/'collection.json')
image=root/cache['file']
tree=p/'plr110.adt'
assert sha(image)==cache['sha256'] and cache['mapping_complete'] and not cache['stubbed']
assert sha(tree)==read(p/'native.json')['adt']['sha256']
manifest=read(root/'work/island/audit.json')['components']
items=[]
for tag in ('StaticTrustCache','Cryptex1,SystemTrustCache'):
    r=manifest[tag]
    f=root/'packages/d74ap/ipsw/22G100'/P(r['path']).name
    assert sha(f)==r['sha256']
    items.append(f)
src=(driver/'DarwinBoot.c').read_text()
def between(begin,end):
    start=src.index(begin)
    return src[start:src.index(end,start)]
def testpreamble(name):
    unit=ast.parse((db/'Test'/name).read_text())
    return next(ast.literal_eval(n.value) for n in unit.body if isinstance(n,ast.Assign) and getattr(n.targets[0],'id',None)=='preamble')
kernel=testpreamble('test-kernel-parser.py')
adt=testpreamble('test-adt-window.py')
extra='\n'.join(line for line in adt.splitlines() if any(v in line for v in ('WindowSize.h','DARWIN_INPUT','MAX_UINTN','ALIGN_VALUE','AsciiStrCmp','ScanMem8','IsZeroBuffer')))
code=kernel+'\n'+extra+'\n'+'''
typedef char CHAR8;
#define VOID void
#define SIZE_16KB 16384ULL
#define EFI_PAGE_SIZE 4096ULL
'''
code+=between('typedef struct {','STATIC EFI_HANDLE')
code+=between('STATIC\nEFI_STATUS\nParseKernelHeader','STATIC\nEFI_STATUS\nGetMap')
code+=between('STATIC\nVOID\nPlaceImage','// The table for free memory outside')
code+='''
int check(const UINT8 *b,UINTN n,const UINT8 *dt,UINTN nd,const UINT8 *tc,UINTN nt,UINT64 *result) {
 KERNEL k; LAYOUT layout;
 if (n>WINDOW_SIZE || ParseKernel(b,n,&k)!=EFI_SUCCESS) return 1;
 UINTN at=0,r=MAX_UINTN,t=MAX_UINTN,g=MAX_UINTN,p=MAX_UINTN,e=MAX_UINTN,c=0,i=MAX_UINTN;
 UINT64 w=0;
 BOOLEAN packed=FALSE;
 if(!AdtNode(dt,nd,&at,0,3,&r,&t,&g,&p,&w,&packed,&e,&c,&i) || at!=nd) return 2;
 if(w!=0x100000000ULL || r!=MAX_UINTN || p!=MAX_UINTN || packed ||
    e!=MAX_UINTN || i!=MAX_UINTN || t==MAX_UINTN || nd<16 || t>nd-16 || !IsZeroBuffer(dt+t,16) ||
    g==MAX_UINTN || g>nd-16 || !IsZeroBuffer(dt+g,16)) return 3;
 if(!ValidTrustCaches(tc,nt))return 4;
 UINT64 origin=SIZE_2MB+(k.Base&(SIZE_2MB-1));
 UINT64 na=64ULL*1024ULL;
 PlaceImage(origin,&k,nd,0,nt,na,0,&layout);
 if(layout.Used>w-SIZE_2MB || layout.Args<origin+k.End-k.Base ||
    layout.Tree<layout.Args+EFI_PAGE_SIZE || layout.TrustCache<layout.Tree+nd ||
    layout.Addon<layout.TrustCache+nt || layout.Addon+na>origin+layout.Used)return 5;
 result[0]=w; result[1]=k.Count; result[2]=k.End-k.Base; result[3]=layout.Used;
 result[4]=k.Entry-k.Base; result[5]=layout.Tree-origin; result[6]=layout.TrustCache-origin;
 return 0;
}
'''
with tempfile.TemporaryDirectory(dir=p/'out',prefix='loader-test-') as name:
    d=P(name)
    bundle=d/'original.bundle'
    script=p/'UniXNU/scripts/bundle-ipsw-trust.py'
    assert sp.check_output(['git','-C',root/'work/ios18/ci','show','137740473de6ce9026484f69eb3c5d1703cf77ee:scripts/'+script.name])==script.read_bytes()
    sp.run([sys.executable,script,bundle,*items],check=True)
    info=read(d/'original.bundle.json')
    assert info['modified'] is False and sha(bundle)==info['bundle_sha256']
    tc=bundle.read_bytes()
    count,off1,off2=struct.unpack_from('<3I',tc)
    parts=[tc[off1:off2],tc[off2:]]
    assert count==2 and off1==12
    for raw,f,digest in zip(parts,items,info['modules_sha256'],strict=True):
        assert f.read_bytes().count(raw)==1 and hashlib.sha256(raw).hexdigest()==digest
    (d/'audit.c').write_text(code)
    sp.run(['xcrun','clang','-Wall','-Wextra','-Werror','-O1','-dynamiclib','-I',driver,d/'audit.c','-o',d/'audit.dylib'],check=True)
    lib=C.CDLL(str(d/'audit.dylib'))
    vector=(C.c_uint64*7)()
    lib.check.argtypes=[C.c_char_p,C.c_size_t]*3+[C.POINTER(C.c_uint64)]
    b,dt=image.read_bytes(),tree.read_bytes()
    def check(blob=b,tree=dt,trust=tc,length=None):
        return lib.check(blob,len(blob) if length is None else length,tree,len(tree),trust,len(trust),vector)
    assert check()==0
    values=list(vector)
    def prop_change(key,new):
        prefix=struct.pack('<32sI',key,len(new))
        assert dt.count(prefix)==1
        a=dt.index(prefix)+36
        return dt[:a]+new+dt[a+len(new):]
    tests={'short_kernel':check(length=31),'truncated_adt':check(tree=dt[:-1]),
           'unaligned_request':check(tree=prop_change(b'darwinboot-memory-size',struct.pack('<Q',(4<<30)+1))),
           'wrong_budget':check(tree=prop_change(b'darwinboot-memory-size',struct.pack('<Q',2<<30))),
           'occupied_slot':check(tree=prop_change(b'TrustCache',struct.pack('<QQ',1,1))),
           'occupied_addon_slot':check(tree=prop_change(b'GpuAddon',struct.pack('<QQ',1,1))),
           'truncated_bundle':check(trust=tc[:-1]),'missing_bundle':check(trust=b'')}
    assert list(tests.values())==[1,2,2,3,3,3,4,4],tests
    assert check()==0 and list(vector)==values
result=dict(zip(['window_bytes','kernel_segments','kernel_span','layout_used','entry_offset','tree_offset','trust_offset'],values))
result.update(kernel=sha(image),adt=sha(tree),driver=pin,source_sha256=sha(driver/'DarwinBoot.c'),trust_modules=info,
              negative_cases=tests,allocated_on_hardware=False,entry_executed=False)
(p/'loader.json').write_text(json.dumps(result,indent=2)+'\n')
print('DarwinBoot host parsers accepted kernel + ADT + original modules. Layout bytes',values[3],', rejected',len(tests),'malformed or incompatible cases.')
