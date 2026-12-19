"""Read only selected system inputs over an already authorized, explicit ADB TLS transport."""
import os,sys,pathlib,hashlib,subprocess,re,json
from pathlib import Path
os.umask(0o077)
os.chdir(Path(__file__).resolve().parents[1])
host=sys.argv[1]
assert re.fullmatch(r'192\.168\.10\.\d+:\d+',host)
adb=[str(Path.home()/'Library/Android/sdk/platform-tools/adb'),'-s',host]
def shell(*args):
 return subprocess.check_output(adb+['shell',*args],timeout=35,text=True).strip()
if shell('getprop','ro.build.display.id')!='PLR110_17.0.1.200(CN01)' or shell('getprop','ro.boot.slot_suffix')!='_a' or shell('getprop','ro.product.model')!='PLR110': raise SystemExit('unexpected device')
paths={'live.dtb':'/sys/firmware/fdt','config.gz':'/proc/config.gz'}
paths.update({'gpu/'+n:'/vendor/firmware/'+n for n in ['gen80900_gmu.bin','gen80900_sqe.fw','gen80900_aqe.fw','gen80900_zap.mbn']})
refs={}
for line in Path('work/board/new/board/proprietary-files.txt').read_text().splitlines():
 if not line.startswith('fw/wifi/wcn7750/'): continue
 name,src,sha,_=map(str.strip,line.split('|')); src=src.split(':')[-1]
 if not re.fullmatch(r'/(vendor/firmware_mnt/image|odm/etc/wifi)/wcn7750/[A-Za-z0-9_]+\.[a-zA-Z0-9]+',src) or Path(src).name!=Path(name).name: raise ValueError(src)
 name='wifi/'+Path(src).name;paths[name]=src;refs[name]=sha
for part in ('dtbo','uefi','vendor_boot','boot','init_boot','vbmeta','abl','xbl','xbl_config'):
 paths['images/'+part+'_a.img']='/dev/block/by-name/'+part+'_a'
rows=[]
for k,v in paths.items():
 f=Path('device')/k; f.parent.mkdir(parents=True,exist_ok=True); tmp=f.with_suffix(f.suffix+'.part')
 try:
  sha=shell('sha256sum',v).split()[0];assert re.fullmatch('[a-f0-9]{64}',sha)
  if not f.exists():
   with tmp.open('wb') as out: subprocess.run(adb+['exec-out','cat',v],stdout=out,timeout=240,check=True)
  output=tmp if not f.exists() else f
  with output.open('rb') as stream: actual=hashlib.file_digest(stream,'sha256').hexdigest()
  if actual!=sha: raise RuntimeError('host checksum mismatch')
  if output==tmp:tmp.rename(f)
  row=dict(path=k,source=v,size=f.stat().st_size,sha256=sha)
  if k in refs:row['matching_archive']=refs[k]==sha
 except Exception as e:row=dict(path=k,error=str(e))
 print(row,flush=True);rows.append(row)
 Path('device/manifest.json').write_text(json.dumps(rows,indent=2)+'\n')
