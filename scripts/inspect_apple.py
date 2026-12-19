"""Local only. Require en0 download finalization, use UniXNU 1377404, check 22G100. No Apple account, mounting or device I/O."""
import json,sys,os,re,hashlib,struct,subprocess,concurrent.futures,shutil
from pathlib import Path as P
from profile import load
from unixnu import ipsw,udif
from unixnu.util import sha256_file
os.umask(0o077)
os.environ['PATH']=str(P('work/bin').resolve())+':/usr/bin:/bin:/usr/sbin:/sbin'
if not __debug__:raise SystemExit('do not use -O')
meta=json.loads(P('packages/ipsw.json').read_text())
ref=json.loads(P('work/ios18/donor-reference.json').read_text())
path=P('packages')/meta['url'].split('/')[-1]
assert meta==ref['archive'] and path.stat().st_size==meta['filesize']
ctx=load();ctx.out_root=P('packages')
assert ctx.board['ipsw']['url']==meta['url']
p=ipsw.Ipsw(ctx,spec=str(path.resolve()))
report={'archive':path.name,'build':p.manifest['ProductBuildVersion'],'version':p.manifest['ProductVersion'],'identity':p.identity['Info']['DeviceClass'],'chip':p.identity['ApChipID'],'board':p.identity['ApBoardID'],'components':{}}
assert P('work/early.plist').read_bytes()==p.zip.read('BuildManifest.plist')
for k in ctx.board['ipsw']['fetch']:
 f=p.extract(k);report['components'][k]={'path':p.member(k),'size':f.stat().st_size,'sha256':sha256_file(f)}
kc=ipsw.kernelcache(ctx,p)
raw=kc.read_bytes()
entry=struct.unpack_from('<8I',raw)
ncmds=entry[4];pos=32;filesets=0
for i in range(ncmds):
 cmd,sz=struct.unpack_from('<II',raw,pos);assert sz>=8 and pos+sz<=len(raw)
 if cmd==0x80000035:filesets+=1
 pos+=sz
darwin=re.search(rb'Darwin Kernel Version [ -~]{8,300}',raw)[0].decode()
report.update(kernelcache_sha256=sha256_file(kc),darwin=darwin,filesets=filesets)
assert '11417.140.69' in darwin and report['kernelcache_sha256']==ref['profile']['kernelcache_sha256_decompressed_macho']
print(report,flush=True)
P('reports/ios18.json').write_text(json.dumps(report,indent=2)+'\n')
del raw
def unpack(name):
 source=ipsw.Ipsw(ctx,spec=str(path.resolve()))
 key='OS' if name=='OS' else 'Cryptex1,SystemOS'
 f=source.extract(key)
 assert f.suffix=='.aea'
 print('Offline AEA',name,f,flush=True)
 plain=ipsw.decrypt_aea(f)
 img=udif.Image(plain)
 expected=ref['raw_apfs'][name]
 print('Opened',name,img.size,'chunks',len(img.chunks or []),flush=True)
 assert img.size==expected['image_bytes']
 out=plain.parent/(name+'.raw.dmg')
 if img.chunks is None:
  if not out.exists():os.link(plain,out)
 elif not out.exists():
  # Built-in macOS UDIF decoder does not mount the image.
  dest=out.with_suffix('.cdr')
  if not dest.exists():subprocess.run(['/usr/bin/hdiutil','convert',str(plain),'-format','UDTO','-o',str(dest)],check=True)
  assert dest.stat().st_size==img.size
  dest.rename(out)
 assert out.stat().st_size==img.size
 with out.open('rb') as fd:
  r=subprocess.run(['work/board/ramroot/host/out/verify22','work/ios18/nuwa-locked/scripts/policies/ios-18.6.2-22G100',name,'3'],stdin=fd,stdout=subprocess.PIPE,text=True,check=True)
 print(r.stdout,flush=True)
 stats=json.loads(r.stdout.strip().splitlines()[-1]);assert stats['sha256']==expected['image_sha256']
 P('reports/'+name+'.json').write_text(json.dumps(stats,indent=2)+'\n')
 return stats
with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
 results=list(pool.map(unpack,['SystemOS','OS']))
report['sha256']=sha256_file(path);assert report['sha256']==meta['sha256sum']
report['verified_volumes']=results
P('reports/ios18.json').write_text(json.dumps(report,indent=2)+'\n')
