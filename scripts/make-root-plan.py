"""Bind D64AP volumes to scatter/gather records; never transmit, write or mount them."""
import hashlib,json,os,struct,uuid,sys
from pathlib import Path as P
os.chdir(P(__file__).resolve().parents[1])
if not __debug__:raise SystemExit('do not use -O')
assert sys.argv[1:] in ([],['--compact'])
compact=len(sys.argv)>1
source='compact' if compact else 'packed'
dest=P('builds/ramroot/compact' if compact else 'builds/ramroot')
dest.mkdir(exist_ok=True,parents=True)
output=P('reports/ram-segments-compact.json' if compact else 'reports/ram-segments.json')
root=P('packages/ramroot')
policy=P('work/ios18/nuwa-locked/scripts/policies/ios-18.6.2-22G100')
ref=json.loads(P('work/ios18/donor-reference.json').read_text())['raw_apfs']
chunk=131072; limit=256<<20
def hexc(b):return '{'+','.join('0x%02x'%x for x in b)+'}'
def readexact(f,n):
 b=f.read(n);assert len(b)==n;return b
def record(f,at,n,first,count):
 f.seek(at);h=hashlib.sha256();left=n
 while left:
  b=readexact(f,min(1<<20,left));left-=len(b);h.update(b)
 return dict(offset=at,n=n,first_frame=first,frame_count=count,sha256=h.hexdigest())
header=['/* Generated from independently verified local volumes. No physical addresses. */','#include "plr.h"']
reports=[]
for vi,name in enumerate(('SystemOS','OS')):
 info=json.loads(P('reports/'+source+'-'+name+'.json').read_text())
 assert info['signed_table_matches'] and info['sequential_readback_bytes']==info['raw_bytes']==ref[name]['image_bytes']
 assert info['sha256']==ref[name]['image_sha256']
 key=(policy/name/'trusted-key.bin').read_bytes()
 assert hashlib.sha256(key).hexdigest()=='ce81b832ab497c542cfe02ee1accb2368e5636db849d85603fcda550f81aa4c0'
 if vi==0:
  header.append('const uint8_t plr_key[VR_KEY_BYTES]='+hexc(key)+';')
 packed=root/info['directory']/'root.zst';envelope=packed.with_name('root.vroot')
 assert packed.stat().st_size==info['packed_bytes']
 assert envelope.stat().st_size==info['policy_bytes']
 nf=(info['raw_bytes']+chunk-1)//chunk;ts=17+nf*8;end=info['packed_bytes']-ts
 parts=[]
 with packed.open('rb') as f:
  f.seek(end);table=readexact(f,ts)
  assert struct.unpack_from('<2I',table)==(0x184d2a5e,ts-8) and struct.unpack_from('<IBI',table,ts-9)==(nf,0,0x8f92eab1)
  pos=0;first=0;start=0
  for i in range(nf):
   clen,ulen=struct.unpack_from('<II',table,8+i*8)
   assert 0<clen<chunk+2048 and ulen==min(chunk,info['raw_bytes']-i*chunk)
   if pos+clen-start>limit:
    parts.append(record(f,start,pos-start,first,i-first));first=i;start=pos
   pos+=clen
  assert pos==end
  parts.append(record(f,start,pos-start,first,nf-first))
  index=record(f,end,ts,nf,0)
  f.seek(0);assert hashlib.file_digest(f,'sha256').hexdigest()==info['archive_sha256']
 with envelope.open('rb') as f: proof=record(f,0,info['policy_bytes'],0,0)
 assert len(parts)<64
 if compact:
  assert info['level_requested']==15 and info['proof_sha256']==proof['sha256'] and info['saved_bytes']>0
 spec={'volume':name,'source':info['directory'],'raw_bytes':info['raw_bytes'],'uuid':ref[name]['volume_uuid'],'image_sha256':info['sha256'],'frame_count':nf,'pieces':parts,'index':index,'proof':proof}
 reports.append(spec)
 header.append('const struct plr_plan plr_'+name+'={'+str(info['raw_bytes'])+'ULL,'+str(nf)+','+str(len(parts))+','+hexc(uuid.UUID(spec['uuid']).bytes)+','+hexc(bytes.fromhex(info['sha256']))+',')
 def entry(k):return '{%dU,%dU,%dU,%s},'%(k['n'],k['first_frame'],k['frame_count'],hexc(bytes.fromhex(k['sha256'])))
 header.extend([entry(index),entry(proof),'{',*[entry(k) for k in parts],'}};'])
 print(name,len(parts),'data segments, bytes',sum(k['n'] for k in parts),flush=True)
(dest/'plans.c').write_text('\n'.join(header)+'\n')
output.write_text(json.dumps(reports,indent=2)+'\n')
