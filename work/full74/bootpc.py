"""Resolve a photographed, unslid PC against only the submitted full74 image."""
from pathlib import Path
import bisect,hashlib,json,re,sys
here=Path(__file__).resolve().parent
sys.path.insert(0,str(here.parents[1]/'port-full74/XnuPrelink'))
from kc_image import Image

def read(path):
    return json.loads(path.read_text())

def load(boot):
    if not re.fullmatch(r'[0-9a-f]{16}',boot):raise ValueError('full boot id required')
    folder=here/'out'/boot
    info=read(folder/'boot.json')
    submitted=read(folder/'submitted.json')
    extent=read(folder/'source/kernel-extent.json')
    if (submitted['requested_nonce']!=boot or info['nonce']!=boot or
        submitted['image']!=info['image_sha256'] or extent['volume_sha256']!=info['payload']['sha256'] or
        not 0<extent['offset']<extent['offset']+extent['length']<=128*1024**2):
        raise ValueError('archive does not match the submission')
    with (folder/'boot.img').open('rb') as f:
        f.seek(0x801000+extent['offset'])
        kc=f.read(extent['length'])
    if not hashlib.sha256(kc).hexdigest()==extent['kernel_sha256']==submitted['kernel']==info['kernel']:
        raise ValueError('kernel digest mismatch')
    return Image(kc)

def identify(im,pc):
    if pc%4:raise ValueError('unaligned PC')
    for bundle,(_,off) in im.entries.items():
        m=Image(im.data,off)
        for s in m.segments:
            if s['name']!='__TEXT_EXEC' or not s['va']<=pc<s['va']+s['filesize']:continue
            starts=m.function_starts()
            i=bisect.bisect_right(starts,pc)-1
            if i<0 or starts[i]<s['va']:return dict(bundle=bundle,pc=hex(pc))
            fn=starts[i]
            return dict(bundle=bundle,pc=hex(pc),start=hex(fn),offset=hex(pc-fn),symbols=m.symbols().get(fn,[]))
    raise ValueError('PC outside archived executable segments, verify the photo and slide')

if __name__=='__main__':
    if len(sys.argv)<3:raise SystemExit('bootpc.py BOOT_ID FULL_HEX_PC [FULL_HEX_LR ...]')
    archive=load(sys.argv[1])
    for addr in sys.argv[2:]:print(json.dumps(identify(archive,int(addr,16))))
