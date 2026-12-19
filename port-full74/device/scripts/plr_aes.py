"""Bind UniXNU SoftwareAES to D74AP's retained IOCryptoAcceleratorFamily."""
from plr_build import *

def build_aes(a, digest):
    sys.path.insert(0,str(tree/'kits/XnuPrelink'))
    from kc_image import Image,scan
    repo=tree/'drivers/SoftwareAES'
    # Use the upstream software-key-only implementation. The newer header
    # declares getAlgorithmName on the parent, as required by 22G100 slot 168.
    revision='4a45326da5c2cd6fe6813d79ee43db20805628af'
    src=a.out/'NativeAES.cpp'
    src.write_bytes(sp.check_output(['git','-C',repo,'show',revision+':NativeAES.cpp']))
    assert sha(src)=='e05761b7c7a5077f695a108b522cc5b4b77ffc65be7c1ddf731fa37168499f22'
    header=repo/'OriginalAESABI.h'
    assert sha(header)=='2b3f65a6244a20b23429725d16cdff87e36331602b893e863ebc44578a74dcf7'
    (a.out/header.name).write_bytes(header.read_bytes())
    obj=a.compile(src,['-DNATIVE_AES_DARWIN26=1'],late=True)
    probe=project/'work/ios18/nuwa-locked/package/SoftwareAesProbe.cpp'
    assert sha(probe)=='532bc9a90160cfbbd51e45597946b4e0e2f9df7654abb0cb4970504e361c7d06'
    a.compile(probe)
    kc=project/'packages/d74ap/ipsw/22G100/kernelcache.decompressed'
    assert sha(kc)==digest=='6a90ce97f3b8927c69235a0cf01b0d01a16f36b30dcc15fcf5a0f2d695df1c9d'
    x=Image(kc.read_bytes())
    owner='com.apple.iokit.IOCryptoAcceleratorFamily'
    family=Image(x.data,x.entries[owner][1])
    f=x.fixups()
    v=0xfffffff007d756b8
    def refs(fn,length):
        return [t for _,t,_ in scan(x.read(fn,length),fn)[1]]
    def target(fn,length):
        call,=scan(x.read(fn,length),fn)[0]
        return call[1]
    assert x.read(refs(0xfffffff009b30700,32)[0],17)==b'IOAESAccelerator\0'
    assert x.read(0xfffffff009b3071c,4)==bytes.fromhex('03248052') # sizeof = 0x120
    meta,=refs(f[v+7*8][0],16)
    assert x.read(refs(f[v+168*8][0],16)[0],8)==b'AES-CBC\0'
    ctor=0xfffffff009b30750
    assert refs(ctor,52)==refs(ctor+52,52)==[v-16]
    assert target(ctor,52)==target(ctor+52,52)==0xfffffff009b3379c
    dtor=f[v][0]-8
    assert target(dtor,8)==target(dtor+8,8)==0xfffffff009b33804
    bindings={'__ZN16IOAESAcceleratorC2EPK11OSMetaClass':ctor,
              '__ZN16IOAESAcceleratorD2Ev':dtor,
              '__ZN16IOAESAccelerator10gMetaClassE':meta}
    vt=dispatch(obj,'__ZTV9NativeAES')
    assert len(vt)==181 and v+len(vt)*8 not in f
    for i,(sym,attrs) in enumerate(vt):
        ptr,*auth=f[v+8*i]
        assert tuple(auth)==attrs and 'pure_virtual' not in sym,(i,sym,auth,attrs)
        if 168<=i<=172: assert sym.startswith('__ZN9NativeAES')
        if i>=173:
            assert sym.startswith('__ZN16IOAESAccelerator')
            bindings[sym]=ptr
    need={s for s in output('nm','-uj',obj).splitlines() if 'Accelerator' in s}
    assert need==set(bindings)
    assert all(p in family.function_starts() for p in bindings.values() if p!=meta)
    return dict(owner=owner,source=sha(src),revision=revision,header=sha(header),
                probe=sha(probe),vtable=hex(v),slots=len(vt),imports={n:hex(p) for n,p in bindings.items()})
