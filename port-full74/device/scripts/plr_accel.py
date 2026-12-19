"""Bind only UniXNU's offline IOService subclass to D74AP 22G100 IOGPUFamily."""
from plr_build import *

def build_accel(a, digest):
    sys.path.insert(0,str(tree/'kits/XnuPrelink'))
    from kc_image import Image,scan
    repo=project/'work/ios18/AdrenoMetal-bfb49d4'
    src=repo/'NativeOfflineAccelerator.cpp'
    header=repo/'OriginalAcceleratorABI.h'
    assert sha(src)=='c9afd3dc3b0924370232f9da04273d5aabe0274f5cd624af65882f3fb7cabe33'
    assert sha(header)=='2eb54113be34c87f574d278716da09d00aac6211b7542b585510ef2a01d25c05'
    obj=a.compile(src,late=True)
    a.compile(kit/'PlrCpuDisplay.cpp')
    kc=project/'packages/d74ap/ipsw/22G100/kernelcache.decompressed'
    assert sha(kc)==digest=='6a90ce97f3b8927c69235a0cf01b0d01a16f36b30dcc15fcf5a0f2d695df1c9d'
    x=Image(kc.read_bytes())
    owner='com.apple.iokit.IOGPUFamily'
    family=Image(x.data,x.entries[owner][1])
    f=x.fixups()
    v=0xfffffff007d8f880
    ctor=0xfffffff009bcbaf0
    dtor=0xfffffff009bcbb58
    def refs(p,size):return [t for _,t,_ in scan(x.read(p,size),p)[1]]
    def calls(p,size):return [t for _,t,_ in scan(x.read(p,size),p)[0]]
    assert x.read(refs(0xfffffff009bcbaac,20)[0],16)==b'IOAcceleratorES\0'
    assert x.read(0xfffffff009bcbabc,4)==bytes.fromhex('03118052') # mov w3, #0x88
    assert refs(ctor,104)==[v-16]*2 and calls(ctor,104)==[0xfffffff008584e54]*2
    assert dtor+8==f[v][0] and calls(dtor,16)==[0xfffffff008584eac]*2
    meta,=refs(f[v+56][0],16)
    assert meta==0xfffffff00a7809c8 and family.section(meta)['name']=='__common'
    assert {ctor,dtor}<=set(family.function_starts())
    methods=dispatch(obj,'__ZTV24NativeOfflineAccelerator')
    assert len(methods)==168 and v+8*len(methods) not in f
    for i,(symbol,attr) in enumerate(methods):
        assert tuple(f[v+8*i][1:])==attr and 'pure_virtual' not in symbol,(i,symbol)
    imports={'__ZN15IOAcceleratorESC2EPK11OSMetaClass':ctor,
             '__ZN15IOAcceleratorESD2Ev':dtor,'__ZN15IOAcceleratorES10gMetaClassE':meta}
    assert {n for n in output('nm','-uj',obj).splitlines() if '15IOAcceleratorES' in n}==set(imports)
    return dict(owner=owner,source=sha(src),header=sha(header),vtable=hex(v),
                slots=len(methods),imports={n:hex(p) for n,p in imports.items()})
