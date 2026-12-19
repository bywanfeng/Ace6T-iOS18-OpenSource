"""Compile the exact arm_vm_init split-segment branch on the host against real fileset load commands."""
import hashlib,json,struct,subprocess as sp,sys,tempfile,ctypes
from pathlib import Path
p=Path(__file__).resolve().parent
if not __debug__:raise SystemExit('Assertions required')
sys.path.insert(0,str(p/'XnuPrelink'))
from kc_image import Image
def read(path):return json.loads(path.read_text())
out=Path(read(p/'resolved.json')['output'])
src=out/'tree/.cache/xnu-work'
vm=(src/'osfmk/arm64/arm_vm_init.c').read_text()
mh=(src/'libkern/kernel_mach_header.c').read_text()
start=vm.index('/* PLR110 fileset:')
branch=vm[start:vm.index('// fileset has kext PRELINK_DATA',start)]
start=vm.index('vm_kernel_etext = segTEXTEXECB + segSizeTEXTEXEC;')
top=vm[start:vm.index('\n\t} else {',start)]
def func(s):
    i=mh.index(s)
    return mh[i:mh.index('\n}',i)+2]+'\n'
code='''
#include <stdint.h>
#include <string.h>
#include <mach-o/loader.h>
typedef struct mach_header_64 kernel_mach_header_t;
typedef struct segment_command_64 kernel_segment_command_t;
typedef uintptr_t vm_offset_t;
#define LC_SEGMENT_KERNEL LC_SEGMENT_64
#define PAGE_MASK 4095UL
#define panic(...) return 1
#define check_assert(x) do { if (!(x)) return 2; } while (0)
#ifdef assert
#undef assert
#endif
#define assert(x) check_assert(x)
'''
code+=func('kernel_segment_command_t *\ngetsegbynamefromheader(')
code+=func('void *\ngetsegdatafromheader(')
code+='''
int audit(kernel_mach_header_t *kc_mh,kernel_mach_header_t *kernel,unsigned long *out) {
 unsigned long segSizeKCTEXTEXEC,segSizeKLD,segSizeLAST,segSizeTEXTEXEC,segSizeDATA,n;
 unsigned long segSizeKCDATACONST,segSizeDATACONST,segSizeLASTDATACONST,segSizePLKDATACONST;
 unsigned long segKCTEXTEXECB=(uintptr_t)getsegdatafromheader(kc_mh,"__TEXT_EXEC",&segSizeKCTEXTEXEC);
 unsigned long segTEXTEXECB=(uintptr_t)getsegdatafromheader(kernel,"__TEXT_EXEC",&segSizeTEXTEXEC);
 unsigned long segKLDB=(uintptr_t)getsegdatafromheader(kernel,"__KLD",&segSizeKLD);
 unsigned long segLASTB=(uintptr_t)getsegdatafromheader(kernel,"__LAST",&segSizeLAST);
 unsigned long segDATACONSTB=(uintptr_t)getsegdatafromheader(kernel,"__DATA_CONST",&segSizeDATACONST);
 unsigned long segLASTDATACONSTB=(uintptr_t)getsegdatafromheader(kernel,"__LASTDATA_CONST",&segSizeLASTDATACONST);
 unsigned long segPLKDATACONSTB=(uintptr_t)getsegdatafromheader(kernel,"__PLK_DATA_CONST",&segSizePLKDATACONST);
 unsigned long segKCDATACONSTB=0;
 unsigned long base=(uintptr_t)getsegdatafromheader(kernel,"__DATA",&segSizeDATA);
 unsigned long edata=base+segSizeDATA,vm_kernel_etext,vm_kernel_slid_top;
 unsigned long vm_slinkedit=(uintptr_t)getsegdatafromheader(kc_mh,"__LINKEDIT",&n);
 unsigned long segPLKTEXTEXECB,segSizePLKTEXTEXEC;
 unsigned long vm_kernel_builtinkmod_text=0,vm_kernel_builtinkmod_text_end=0;
'''+branch+top+'''
 out[0]=segPLKTEXTEXECB; out[1]=segSizePLKTEXTEXEC;
 out[2]=vm_kernel_etext; out[3]=vm_kernel_slid_top;
 out[4]=vm_kernel_builtinkmod_text; out[5]=vm_kernel_builtinkmod_text_end;
 out[6]=segPLKDATACONSTB; out[7]=segSizePLKDATACONST;
 return 0;
}
'''
report=read(p/'collection.json')
data=(p.parent/report['file']).read_bytes()
assert hashlib.sha256(data).hexdigest()==report['sha256']
kc=Image(data)
offset=kc.entries['com.apple.kernel'][1]
kernel=Image(data,offset)
roots={s['name']:s for s in kc.segments}
inner={s['name']:s for s in kernel.segments}
assert inner['__LAST']['va']>roots['__TEXT_EXEC']['va']+roots['__TEXT_EXEC']['size']
for name in ['__KERN_TEXT_EXEC','__KERN_KLD','__TEXT_EXEC']:
    assert struct.unpack_from('<II',data,roots[name]['command_offset']+56)==(5,5)
for s in kc.segments:
    maximum,initial=struct.unpack_from('<II',data,s['command_offset']+56)
    assert not (maximum & 2 and maximum & 4) and not initial & ~maximum
assert roots['__DATA']['va']<=inner['__PRELINK_DATA']['va'] and inner['__PRELINK_DATA']['va']+inner['__PRELINK_DATA']['size']<=roots['__DATA']['va']+roots['__DATA']['size']
deferred_const='__KERN_DATACONST' in roots
if deferred_const:
    assert '__KERN_LASTDC' in roots
    for name in ('__KERN_DATACONST','__KERN_LASTDC'):
        assert struct.unpack_from('<II',data,roots[name]['command_offset']+56)==(1,1)
    assert (roots['__KERN_DATACONST']['va'],roots['__KERN_DATACONST']['size'])==(inner['__DATA_CONST']['va'],inner['__DATA_CONST']['size'])
    assert (roots['__KERN_LASTDC']['va'],roots['__KERN_LASTDC']['size'])==(inner['__LASTDATA_CONST']['va'],inner['__LASTDATA_CONST']['size'])
    assert inner['__LASTDATA_CONST']['va']>roots['__DATA_CONST']['va']+roots['__DATA_CONST']['size']
else:
    a,b=roots['__DATA_CONST'],inner['__LASTDATA_CONST']
    assert a['va']<=b['va'] and b['va']+b['size']<=a['va']+a['size']
def header(m):
    length=struct.unpack_from('<I',m.data,m.at+20)[0]+32
    return m.data[m.at:m.at+length]
hdr=header(kc)
member=header(kernel)
with tempfile.TemporaryDirectory(dir=p/'out',prefix='vm-check-') as nm:
    d=Path(nm)
    (d/'layout.c').write_text(code)
    sp.run(['xcrun','clang','-Wall','-Wextra','-Werror','-O2','-dynamiclib',d/'layout.c','-o',d/'layout.dylib'],check=True)
    lib=ctypes.CDLL(str(d/'layout.dylib'))
    values=(ctypes.c_ulong*8)()
    lib.audit.argtypes=[ctypes.c_char_p,ctypes.c_char_p,ctypes.POINTER(ctypes.c_ulong)]
    assert lib.audit(hdr,member,values)==0
    # A829 firmware can put __DATA after __KLD. arm_vm_init computes the
    # upper bound from all three regions even for the split fileset.
    native_data=inner['__DATA']
    data_root=roots.get('__KERN_DATA',roots['__DATA'])
    end_data=native_data['va']+native_data['size']
    end_const=inner['__LASTDATA_CONST']['va']+inner['__LASTDATA_CONST']['size']
    assert data_root['va']<=native_data['va'] and end_data<=data_root['va']+data_root['size']
    if '__KERN_DATA' in roots:
        assert (data_root['va'],data_root['size'])==(native_data['va'],native_data['size'])
        assert struct.unpack_from('<II',kc.data,data_root['command_offset']+56)==(3,3)
        assert native_data['va']>=inner['__KLD']['va']+inner['__KLD']['size']
    expected_top=max(roots['__LINKEDIT']['va'],inner['__KLD']['va'],end_data,end_const)
    assert values[:4]==[roots['__TEXT_EXEC']['va'],roots['__TEXT_EXEC']['size'],inner['__KLD']['va'],expected_top]
    kext_text=roots['__TEXT_EXEC']
    assert values[4:6]==[kext_text['va'],kext_text['va']+kext_text['size']]
    if deferred_const:
        assert values[6:8]==[roots['__DATA_CONST']['va'],roots['__DATA_CONST']['size']]
    else:
        tail_start=inner['__LASTDATA_CONST']['va']+inner['__LASTDATA_CONST']['size']
        assert values[6:8]==[tail_start,roots['__DATA_CONST']['size']-(tail_start-roots['__DATA_CONST']['va'])]
    negatives=[]
    for key,seg in [('root',roots),('member',inner)]:
        root_names=['__KERN_TEXT_EXEC','__KERN_KLD']+(['__KERN_DATACONST','__KERN_LASTDC'] if deferred_const else [])
        member_names=['__TEXT_EXEC','__KLD','__LAST']+(['__DATA_CONST','__LASTDATA_CONST'] if deferred_const else [])
        for name in (root_names if key=='root' else member_names):
            for field,off in [('va',24),('size',32)]:
                damaged=bytearray(hdr if key=='root' else member)
                location=seg[name]['command_offset']+off-(0 if key=='root' else offset)
                struct.pack_into('<Q',damaged,location,seg[name][field]+4096)
                args=(bytes(damaged),member) if key=='root' else (hdr,bytes(damaged))
                assert lib.audit(*args,values)==1
                negatives.append(key+'.'+name+'.'+field)
    # The standard contained layout still uses the stock checks.
    original=Image((p.parent/'packages/d74ap/ipsw/22G100/kernelcache.decompressed').read_bytes())
    original_kernel=Image(original.data,original.entries['com.apple.kernel'][1])
    assert lib.audit(header(original),header(original_kernel),values)==0
    assert values[4:6]==[0,0]
assert 'plr-fileset-layout.patch' in (p/'device/patches/xnu/series').read_text()
bound=b'PLR110: inconsistent fileset executable layout' in data
if deferred_const:
    assert b'PLR110: inconsistent fileset const layout' in data
result=dict(collection=report['sha256'],code_sha256=hashlib.sha256(code.encode()).hexdigest(),
    guard_in_binary=bound,standard=True,deferred=True,kernel_top=hex(expected_top),data_end=hex(end_data),rejected=negatives,execution_on_phone=False)
print('Actual XNU source accepted both layouts, rejected',len(negatives),'mismatches. Guard in binary:',bound)
if not bound:sys.exit('Tested code not in the current collection yet')
(p/'layout.json').write_text(json.dumps(result,indent=2)+'\n')
