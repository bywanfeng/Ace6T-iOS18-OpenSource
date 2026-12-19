"""Explore RAM capacity in a model. No UEFI memory claims, device I/O, or boot arguments."""
import sys, ctypes as C, subprocess as sp, os, struct, hashlib, json, re, random
from pathlib import Path as P
os.chdir(P(__file__).resolve().parents[1])
if not __debug__:raise SystemExit('requires assertions')
assert sys.argv[1:] in ([],['--compact'])
suffix='-compact' if len(sys.argv)>1 else ''
M=1<<20;G=1<<30; gran=16384;mask=(1<<64)-1
def up(n,a=gran):return ((n+a-1)//a)*a
def read(p):return json.loads(P(p).read_text())
def sha(p):
 with P(p).open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
db=P('work/board/pinned/DarwinBoot')
def run(*args):return sp.check_output(args,text=True).strip()
assert run('git','-C',db,'rev-parse','HEAD')=='98f528dd3c367c22de8635254494b52a0d67e343'
assert not run('git','-C',db,'status','--porcelain','--','DarwinBootPkg/Driver','Test')
dest=P('builds/placement');dest.mkdir(exist_ok=True,parents=True)
sp.run(['clang','-Wall','-Werror','-O2','-dynamiclib','-I'+str(db/'DarwinBootPkg/Driver'),'src/host/window.c','-o',dest/'window.dylib'],check=True)
lib=C.CDLL(str((dest/'window.dylib').resolve()))
ptr=C.c_void_p;U=C.c_uint64; countptr=C.POINTER(U)
lib.start.argtypes=[ptr,U,U,U,U,U,U,U,ptr];lib.start.restype=U
lib.reserve.argtypes=[U];lib.reserve.restype=U
lib.legal.argtypes=[U];lib.legal.restype=C.c_int
lib.outside.argtypes=[ptr,U,U,U,U,countptr,U,countptr];lib.outside.restype=U
assert lib.legal(8*G) and not lib.legal(8*G+2*M)
dts=P('device/live.dtb')
assert sha(dts)==next(v['sha256'] for v in read('device/manifest.json') if v['path']=='live.dtb')
dtc=P('work/dtc-1.8.1')
cells=[int(c,16) for c in sp.check_output([dtc/'fdtget','-t','x',dts,'/memory','reg'],env={**os.environ,'DYLD_LIBRARY_PATH':str((dtc/'libfdt').resolve())},text=True).split()]
banks=sorted((a<<32|b,c<<32|d) for a,b,c,d in zip(*[iter(cells)]*4) if (a<<32|b)>=0x8c0000000)
assert banks==[(0x8c0000000,5*G),(0xa00000000,8*G)]
lo,split=banks[0][0],banks[1][0]
records=[]
for line in P('device/iomem.txt').read_text().splitlines():
 m=re.fullmatch(r'\s*([\da-f]+)-([\da-f]+) : (.*)',line)
 if m:
  a,b=int(m[1],16),int(m[2],16)+1
  if b>lo:records.append((a,b,m[3]))
assert records[0][0]==lo and records[0][2]=='System RAM'
end=min(banks[1][0]+banks[1][1],records[0][1],min(a for a,b,t in records[1:]))
# Exclude every child and the small gaps after the first reserved interval.
assert end-lo==read('work/uefi-dev/out/board.json')['high']['android_only_difference'][0]['bytes']
reports=read('reports/ram-segments'+suffix+'.json')
needs=[]
for vol in reports:
 for i,part in enumerate(vol['pieces']+[vol['index'],vol['proof']]):
  needs.append((vol['volume']+'-'+str(i),part['n']))
assert 6<=len(needs)<=130 and max(n for label,n in needs)<=256*M
root_bytes=sum(n for label,n in needs)
root_rounded=sum(up(n) for label,n in needs)
workspaces=sum(up(read('reports/segments'+suffix+'-'+v['volume']+'.json')['workspace_bytes']) for v in reports)
seed=read('work/data-seed/donor-22G100/seed.json')['packed']
assert sha('work/data-seed/donor-22G100/data.dbr')==seed['encoded_sha256']
required=needs+[('Data.seed',seed['encoded_bytes'])]
assert not lib.legal(up(root_rounded+4*G,2*M))
def descriptor(rows):
 return b''.join(struct.pack('<I4xQQQQ8x',kind,base,0,n//4096,8) for (kind,base,n) in rows)
def solution(rows,window,offset=0):
 # Account for the window as a whole; no gaps or loader pages inside it.
 if not lib.legal(window) or not rows:return None
 assert offset%4096==0 and 0<=offset<2*M
 for i,(k,a,n) in enumerate(sorted(rows,key=lambda t:t[1])):
  if n<=0 or (n|a)&4095 or a<lo or a+n>end or k not in (0,7):raise ValueError('invalid input')
  if i and a<last:raise ValueError('overlap')
  last=a+n
 raw=descriptor(rows);use=U();size=U();arr=(U*128)()
 base=lib.start(raw,len(raw),48,offset,window,window,mask,0,C.byref(use))
 if not base or use.value!=window:return None
 count=lib.outside(raw,len(raw),48,base,window,arr,64,C.byref(size))
 ranges=[]
 for i in range(count):
  l,r=arr[2*i],arr[2*i]+arr[2*i+1]
  # Split even adjacent DT banks, no allocation assumed to span a firmware descriptor.
  for k,a,n in rows:
   if k!=7:continue
   for low,high in [(lo,split),(split,end)]:
    x,y=up(max(l,a,low)),min(r,a+n,high)//gran*gran
    if x<y:ranges.append((x,y))
 assert sum(r-l for l,r in ranges)<=size.value
 return base,sorted(ranges)
rows=[(7,lo,split-lo),(7,split,end-split)]
def fit(rows,window,mode,staging=0,offset=0,detail=False,lazy=False):
 found=solution(rows,window,offset)
 if found is None:return dict(result='no full XNU window')
 base,bins=found
 data=mode*M
 # The driver also supports lazy groups from XNU. Model exclusive preallocated
 # extents here to avoid charging Data twice when comparing window sizes.
 assert not lazy or mode in (256,512)
 table=4*M+(data//16384)*8*int(lazy)
 targets=required+[('Data.table',table)]
 if lazy:mode=0
 targets += [('Data.pool.'+str(i),min(256*M,data-i*256*M)) for i in range((mode+255)//256)]
 if staging: targets+=[('second.buffer',staging)]
 available=sum(r-l for l,r in bins)
 cost=sum(up(n) for label,n in targets)
 record=dict(result='budget deficit',slack=available-cost,available=available,required=cost)
 if cost>available:return record
 placed=[]
 for label,n in sorted(targets,key=lambda pair:-pair[1]):
  size=up(n)
  choices=[(r-l,l,j) for j,(l,r) in enumerate(bins) if r-l>=size]
  if not choices:
   return dict(**{**record,'result':'fragmentation','failed':label})
  _,at,j=min(choices)
  bins[j]=(at+size,bins[j][1])
  assert at%gran==0 and (at>=base+window or at+size<=base) and (at>=split or at+size<=split)
  assert all(at>=a+b or at+size<=a for _,a,b in placed)
  assert any(k==7 and a<=at and at+size<=a+n0 for k,a,n0 in rows)
  placed.append((label,at,size))
 assert sum(r-l for l,r in bins)==available-cost
 record.update(result='fits model',count=len(placed),largest_unused=max(r-l for l,r in bins))
 if detail:
  # Relative coordinates for testing only. No load addresses, boot command, or image generation.
  record.update(model_window_offset=base-lo,relative_extents=[dict(name=l,offset=a-lo,bytes=n) for l,a,n in placed])
 return record
cases=[]
for win in (4096,3840,3584,3072,2560):
 for mode in (2048,512,256):
  for buf in (0,4,16,64,256):
   row=fit(rows,win*M,mode,buf*M)
   cases.append(dict(window_mib=win,data_mib=mode,transient_mib=buf,**row))
   if win==4096 and buf in (0,64):print(win,mode,buf,row['result'],row.get('slack',0)/M,'MiB')
assert not solution([],4*G) and not solution([(7,lo,3*G)],4*G)
assert not solution([(0,lo,split-lo),(0,split,end-split)],4*G)
assert not solution([(7,lo,3*G),(0,lo+3*G,M),(7,lo+3*G+M,G)],4*G)
for bad in [[(7,lo,5*G),(0,lo+M,4096)],[(7,lo,0)],[(7,lo,end-lo+4096)],[(7,lo+1,M)]]:
 try: solution(bad,4*G)
 except ValueError:pass
 else:raise AssertionError('invalid map accepted')
# A best-fit decreasing candidate can lose a full 256 MiB to fragmentation at the bank boundary.
# Distinguish the allocation algorithm's failure from a mathematical impossibility.
picked=fit(rows,4*G,256,16*M,0x4000,True)
print('reference model',picked['result'],picked.get('slack',0)/M,picked.get('failed'))
random.seed(8845)
hist={}
for trial in range(500):
 step=random.choice([1,2,4,8,16,32,64])*M
 cut=split+random.randrange(0,((end-split)-step)//4096)*4096
 sim=[v for v in [(7,lo,split-lo),(7,split,cut-split),(0,cut,step),(7,cut+step,end-cut-step)] if v[-1]]
 random.shuffle(sim)
 verdict=fit(sim,4*G,256,16*M,0x4000)['result']
 hist[verdict]=hist.get(verdict,0)+1
assert sum(hist.values())==500
lazy_profiles=[]
for win in (4096,4352,4608):
 for limit in (256,512):
  plan=fit(rows,win*M,limit,4*M,0x4000,lazy=True)
  lazy_profiles.append(dict(xnu_mib=win,cap_mib=limit,init_pool=up(251*4096),
   max_left_inside_window=win*M-limit*M-workspaces,**plan))
print('4G / lazy pool 512 / 4M buffer',lazy_profiles[1])
assert all(0<=x['cap_mib']<=512 for x in lazy_profiles)
picked4=fit(rows,4*G,256,4*M,0x4000,True)
observed=read('reports/staging'+suffix+'.json')
assert observed['chunk_max']==4*M and observed['padded']==sum(up(n) for label,n in required)
assert observed['slots']==len(required)
report=dict(scope='Offline upper bound only. No EFI descriptors captured. Synthetic conventional memory clipped by captured DT and Linux reservations. No allocations or physical I/O.',
 dt_banks=[n for a,n in banks],linux_system=records[0][1]-lo,limited_to=end-lo,mu_static_high_entries=0,
 conventional_memory_confirmed=False,xnu_external_span_mapping_confirmed=False,hardware_ready=False,
 root_bytes=root_bytes,rounded_root_bytes=root_rounded,root_workspace_inside_xnu=workspaces,
 xnu_head_reserve_inside_4g=lib.reserve(4*G),parser_cap=8*G,seed_bytes=seed['encoded_bytes'],
 alignment=gran,dual_root_fits_8g_parser_alone=bool(lib.legal(up(root_rounded,2*M))),profiles=cases,
 lazy_pool_models=lazy_profiles,with_4m_buffer=picked4,
 model_4g_sparse256_staging16_offset16k=picked,fragmented_simulations=hist,
 methodology='Compares distinct external reserved Data segments, 4 MiB pointer table, external seed, and optional second buffer. XNU window already includes decoder workspaces, kernel, boot tables and user space. No evidence yet that 4 GiB is enough. Lazy pools come from inside that window instead. Model offsets are not hardware locations.')
P('reports/placement'+suffix+'.json').write_text(json.dumps(report,indent=2)+'\n')
print('fragmented',hist,'rounded roots',root_rounded,'head reserve',lib.reserve(4*G))
