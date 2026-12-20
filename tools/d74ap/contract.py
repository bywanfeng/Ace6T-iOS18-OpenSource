"""Board ABI for the D74AP ApplePMGR already in the received fileset."""
from pathlib import Path as P
from hashlib import sha256
import json,struct,sys
root=P(__file__).resolve().parents[2]
port=root/'port-full74'
sys.path.insert(0,str(root/'work/ios18/XnuPrelink-34c8064'))
from kc_image import Image,scan
if not __debug__: raise RuntimeError("Assertions required")
d=root/'work/full74/evidence/pmgr-122817'
d.mkdir(parents=True,exist_ok=True)
data=(root/'packages/d74ap/ipsw/22G100/kernelcache.decompressed').read_bytes()
h=sha256(data).hexdigest()
assert h=='6a90ce97f3b8927c69235a0cf01b0d01a16f36b30dcc15fcf5a0f2d695df1c9d'
im=Image(data)
pm=Image(data,im.entries['com.apple.driver.ApplePMGR'][1])
fix=im.fixups()
def va(a):return 0xfffffff000000000|a
def word(a):
    return int.from_bytes(im.read(va(a),4),'little')
def refs(a,n):
    return scan(im.read(va(a),n),va(a))[:2]
def ref(a,n,t):
    return va(t) in [q for p,q,_ in refs(a,n)[1]]
assert ref(0x924c120,0x4c,0x74f8de6) and im.read(va(0x74f8de6),10)==b'ApplePMGR\0'
assert ref(0x928d74c,0x40,0xa73f460) and ref(0x924c174,0x1c4,0x7c42708)
assert word(0x924c13c)==0x528dd703 and word(0x924c140)==0x72a000a3
assert word(0x928f240)==0x5280e803 and ref(0x928f224,0x44,0x7505a2b)
assert im.read(va(0x7505a2b),13)==b'ApplePMGRNub\0'
assert ref(0x91adea8,0xb0,0x74d8130) and im.read(va(0x74d8130),13)==b'ApplePMGRNub\0'
assert ref(0x91cc448,0x58,0x74d815b) and word(0x91cc48c)==0x52802d09
assert b'No PMGR?' in im.read(va(0x74d815b),26)
calls=dict((p,q) for p,q,_ in refs(0x91adea8,0x2b0)[0])
assert calls[va(0x91ae154)]==va(0x91cc448)
assert calls[va(0x91adf20)]==va(0x92927b0) and calls[va(0x91adf30)]==va(0x9290714)
assert word(0x92927cc)==0xd2814311 and word(0x9290730)==0xd2814411
assert word(0x92927b4)==word(0x9290718)==0xf9404400
assert any(t==va(0x928f584) for _,t,_ in refs(0x928f4cc,0xb8)[0])
assert word(0x928f600)==0xf9004660
v=va(0x7c42718)
slots=[]
for i in range(350):
    target,auth,key,disc,ad=fix[v+8*i]
    assert (auth,key,ad)==(1,0,1)
    slots.append(disc)
assert v+8*350 not in fix and slots[323:325]==[0x3fe5,0x1d2e]
module={s['name']:sha256(im.read(s['va'],s['size'])).hexdigest() for s in pm.segments if s['name'] in ('__TEXT_EXEC','__TEXT')}
report=dict(kernelcache=h,pmgr_segments=module,provider_size=0x56eb8,nub_size=0x740,slots=slots,read_slot=323,write_slot=324,
  imports={n:hex(va(a)) for n,a in {
   '__ZN9ApplePMGRC2EPK11OSMetaClass':0x924c174,'__ZN9ApplePMGRD2Ev':0x924c338,
   '__ZN9ApplePMGR10gMetaClassE':0xa73f460,
   '_sheng_original_pmgr_nub_create':0x928f4cc,
   '_sheng_original_pmgr_nub_read':0x92927b0}.items()})
(d/'d74ap.json').write_text(json.dumps(report,indent=2)+'\n')
