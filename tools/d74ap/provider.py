"""D74AP 22G100 board timer ABI. All inherited methods stay in AppleARMPlatform."""
from pathlib import Path
import hashlib, json, sys
here=Path(__file__).resolve().parent
root=here.parents[1]
here=root/'work/full74/evidence/watchdog-081645'
here.mkdir(parents=True,exist_ok=True)
sys.path.insert(0,str(root/'work/ios18/XnuPrelink-34c8064'))
from kc_image import Image,scan
if not __debug__: raise RuntimeError("Assertions required")
data=(root/'packages/d74ap/ipsw/22G100/kernelcache.decompressed').read_bytes()
digest=hashlib.sha256(data).hexdigest()
assert digest=='6a90ce97f3b8927c69235a0cf01b0d01a16f36b30dcc15fcf5a0f2d695df1c9d'
x=Image(data)
f=x.fixups()
owner='com.apple.driver.AppleARMPlatform'
platform=Image(data,x.entries[owner][1])
v=0xfffffff007ad3618
meta=0xfffffff00a702170
wdt=0xfffffff00888f2ec
assert f[f[0xfffffff007ae77f8][0]][0]==meta
assert x.read(0xfffffff00711dfd1,17)==b'AppleARMIODevice\0'
assert 0xfffffff00711dfd1 in [q for _,q,_ in scan(x.read(0xfffffff00884616c,36),0xfffffff00884616c)[1]]
assert x.read(0xfffffff008846188,4)==bytes.fromhex('031b8052')
assert f[0xfffffff007ae78f0+86*8][0]==wdt
assert x.read(0xfffffff00888f5e4,20).hex()=='e8274729c87e089b297d171b1f0109eba1790054'
slots=[]
imports={'__ZN16AppleARMIODeviceC2EPK11OSMetaClass':0xfffffff0088461bc,
         '__ZN16AppleARMIODeviceD2Ev':0xfffffff008846224,
         '__ZN16AppleARMIODevice10gMetaClassE':meta}
for i in range(178):
    ptr,auth,key,disc,addr=f[v+8*i]
    assert (auth,key,addr)==(1,0,1)
    slots.append(disc)
    if i>=168 and i!=170:
        imports['_plr_wd_nub_'+str(i)]=ptr
assert v+178*8 not in f
assert slots[170]==0xa91c and f[v+170*8][0]==0xfffffff00884646c
for name,ptr in imports.items():
    if ptr!=meta:assert ptr in platform.function_starts(),name
info=dict(owner=owner,kernelcache=digest,parent_size=216,slots=slots,imports={n:hex(p) for n,p in imports.items()},
          watchdog='com.apple.driver.AppleARMWatchdogTimer',clock_site='0xfffffff00888f5ec')
(here/'provider.json').write_text(json.dumps(info,indent=2)+'\n')
