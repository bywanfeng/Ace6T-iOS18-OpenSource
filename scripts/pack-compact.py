"""Second, independent local packing trial. Never replace existing good archives."""
from pathlib import Path as P
import os,subprocess as sp,json,concurrent.futures,hashlib,time
root=P(__file__).resolve().parents[1]
os.umask(0o077);os.chdir(root)
if not __debug__:raise SystemExit('assertions required')
tool=root/'work/board/ramroot/host/out'
pol=root/'work/ios18/nuwa-locked/scripts/policies/ios-18.6.2-22G100'
dest=root/'packages/ramroot'
def sha(p):
 with p.open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
def process(name):
 raw=root/f'packages/ipsw/22G100/{name}.raw.dmg'
 old=json.loads((root/f'reports/packed-{name}.json').read_text())
 info=root/f'reports/compact-{name}.json'
 if not info.exists():
  start=time.monotonic()
  with raw.open('rb') as stream:
   report=json.loads(sp.check_output([tool/'pack22',pol,name,'15'],cwd=dest,stdin=stream,text=True))
  assert all(report[k]==old[k] for k in ('raw_bytes','sha256','policy_bytes','signed_table_matches'))
  assert report['sequential_readback_bytes']==report['raw_bytes'] and report['level_requested']==15
  report['elapsed_seconds']=round(time.monotonic()-start,2)
  report['saved_bytes']=old['packed_bytes']-report['packed_bytes']
  assert report['saved_bytes']>0
  report['proof_sha256']=sha(dest/report['directory']/'root.vroot')
  assert report['proof_sha256']==sha(dest/old['directory']/'root.vroot')
  info.write_text(json.dumps(report,indent=2)+'\n')
 else:report=json.loads(info.read_text())
 print(report,flush=True)
 check=json.loads(sp.check_output([tool/'read22',pol,name,report['directory'],report['archive_sha256']],cwd=dest,text=True))
 assert check['random_reads_including_edges']>=2048
 (root/f'reports/compact-reopen-{name}.json').write_text(json.dumps(check,indent=2)+'\n')
 print('reopened',name,check['random_reads_including_edges'],flush=True)
with concurrent.futures.ThreadPoolExecutor(max_workers=2) as ex:list(ex.map(process,['SystemOS','OS']))
