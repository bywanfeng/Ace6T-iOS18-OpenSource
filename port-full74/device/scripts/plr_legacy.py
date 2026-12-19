"""22G100 D74AP CPU display build. Keep the original module checkout read-only."""
from plr_build import *
import struct

def prepare_legacy(a,abi):
    assert len(abi['slots'])==368 and int(abi['collection_slide'],16)==0
    assert int(abi['instance_size'],16)==0x19c0 and abi['request']['surfaces']==2632
    gop=tree/'drivers/GopFramebuffer'
    assert sha(gop/'NativeLegacyRequest.h')=='81e89e1f40f2f1d0919567f53bc0564c650488843082693d00b9ea256cafae21'
    original=gop/'NativeLegacyDisplay.cpp'
    assert sha(original)=='6fce6b0f3e1a6d0dab7422d5d7b0172a78e1ac65226fab1f22f7cd49e33b0016'
    generator=project/'work/ios18/nuwa-locked/scripts/build-nuwa-legacy-display-27.py'
    assert sha(generator)=='820cabfa71bcb2d10e86f0cedc2fe19951a481e4afa22c9a563c78dd8bc5630a'
    slots=[(int(t,16),int(d,16)) for t,d in abi['slots']]
    code=generator.read_text()
    start=code.index('def require(')
    stop=code.index("print(run(['python3', ROOT / 'scripts/build-arm-driver.py'")
    scope=dict(abi=abi,BASE=168,slots=slots,D=abi['display'],R=abi['request'],slide=0,OUT=a.out,struct=struct)
    exec(compile(code[start:stop],str(generator),'exec'),scope)
    src=a.out/'NativeLegacyDisplay.cpp'
    patch=kit/'PlrGop22G100.patch'
    assert sha(patch)=='fcaa4a80a6748201c4127a58eb18f503c775b26b8bf42c538a4605a97e76e470'
    src.write_bytes(sp.check_output(['patch','-s','-o','-','-i',str(patch),str(original)]))
    assert sha(src)=='ff6df6e252ca8f423df6a2ce9f9c42a357b0a06bcdc643a10d2fc515131a3bc3'
    a.includes.append(gop)
    original_object=a.compile(src,late=True)
    boot=a.compile(kit/'PlrLegacyStart.cpp')
    support=a.compile(kit/'PlrLegacySupport.cpp')
    compiled=dispatch(a.out/'NativeLegacyDisplay.o','__ZTV19NativeLegacyDisplay')
    assert len(compiled)==len(slots)
    symbols=set()
    for obj in (original_object,boot,support):
        symbols.update(output('nm','-uj',obj).splitlines())
    bound={s:int(v,16) for s,v in abi['bindings'].items() if s in symbols}
    required={s for s in symbols if '25IOMobileFramebufferLegacy' in s}
    owned=set()
    for i,((name,attr),(target,disc)) in enumerate(zip(compiled,slots)):
        assert attr==(1,0,disc,1) and 'pure_virtual' not in name,(i,name,attr,disc)
        if name.startswith(('__ZN19NativeLegacyDisplay','__ZNK19NativeLegacyDisplay')):
            owned.add(i)
        if target==int(abi['pure_target'],16):assert i in owned
        if name in required:
            assert bound.setdefault(name,target)==target
    assert required<=set(bound) and len(owned)==24 and len(bound)==205
    assert all(abi['methods'][name] in owned for name in ('kickSwapQueue','validateSwap','startHardware'))
    assert not any(n.startswith(('_native_gpu_trace_','_native_adreno_')) for n in symbols)
    assert any('submitLegacyCpu' in n for n in symbols) and any('copyActiveScanout' in n for n in symbols)
    return bound
