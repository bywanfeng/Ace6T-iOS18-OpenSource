"""Build and independently reopen local random-access archives for two verified D64AP volumes."""
from pathlib import Path as P
import os,subprocess,json,concurrent.futures
root=P(__file__).resolve().parents[1]
os.umask(0o077);os.chdir(root)
tool=root/'work/board/ramroot/host/out'
pol=root/'work/ios18/nuwa-locked/scripts/policies/ios-18.6.2-22G100'
dest=root/'packages/ramroot'
dest.mkdir(exist_ok=True)
def process(name):
 raw=root/f'packages/ipsw/22G100/{name}.raw.dmg'
 expect=json.loads((root/f'reports/{name}.json').read_text())
 info=root/f'reports/packed-{name}.json'
 if not info.exists():
  with raw.open('rb') as stream:
   res=subprocess.check_output([tool/'pack22',pol,name,'3'],cwd=dest,stdin=stream,text=True)
  report=json.loads(res)
  assert all(report[k]==expect[k] for k in ('raw_bytes','sha256','packed_bytes','signed_table_matches','resident_before_buffers'))
  assert report['sequential_readback_bytes']==report['raw_bytes']
  info.write_text(json.dumps(report,indent=2)+'\n')
 else:report=json.loads(info.read_text())
 print(report,flush=True)
 result=subprocess.check_output([tool/'read22',pol,name,report['directory'],report['archive_sha256']],cwd=dest,text=True)
 check=json.loads(result)
 assert check['random_reads_including_edges']>=2048
 (root/f'reports/reopen-{name}.json').write_text(json.dumps(check,indent=2)+'\n')
 print('reopened',name,check['random_reads_including_edges'],flush=True)
with concurrent.futures.ThreadPoolExecutor(max_workers=2) as ex:list(ex.map(process,['SystemOS','OS']))
