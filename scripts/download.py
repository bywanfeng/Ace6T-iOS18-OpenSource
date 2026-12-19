"""Use macOS en0 for each DNS and HTTPS socket. No fallback, proxy, redirects or system resolver."""
import os,json,sys,hashlib,concurrent.futures,urllib.parse,time
from pathlib import Path
from net import resolve,request
os.umask(0o077)
os.chdir(Path(__file__).resolve().parents[1])
m=json.loads(Path(sys.argv[1]).read_text())
url=m['url']; host=urllib.parse.urlsplit(url).hostname
if not (host=='updates.cdn-apple.com' or host.endswith(('.coloros.com','.oppomobile.com','.oppo.com','.oplus.com','.allawnfs.com','.allawntech.com'))):raise ValueError(host)
ips=resolve(host);size=m['filesize'];algo='sha256' if m.get('sha256sum') else 'md5'
name=Path(m.get('name',url.split('/')[-1])).name
f=Path('packages')/name;tmp=f.with_name(name+'.partial');resume=f.with_name(name+'.parts')
step=((size+5)//6 if algo=="md5" else 32<<20)
def verify(file):
 with file.open('rb') as fd: digest=hashlib.file_digest(fd,algo).hexdigest()
 print(file,algo,digest,flush=True)
 if digest!=m[algo+'sum'] or file.stat().st_size!=size:raise ValueError('file verification failed')
if f.exists():verify(f);sys.exit(0)
if not tmp.exists() and resume.exists():raise ValueError('partial missing')
fd=os.open(tmp,os.O_CREAT|os.O_RDWR,0o600)
done=set(map(int,resume.read_text().split())) if resume.exists() else set()
def chunk(idx):
 start=idx*step;end=min(size,start+step)-1
 for i in range(7):
  c=None
  try:
   c,r=request(url,ips,start,end,i+idx)
   if r.getheader('Content-Range').split('/')[-1]!=str(size):raise ValueError('length drift')
   if r.getheader('x-amz-meta-digest-sha256') and m.get('sha256sum')!=r.getheader('x-amz-meta-digest-sha256'):raise ValueError('digest drift')
   pos=start
   while pos<=end:
    data=r.read(min(1<<20,end-pos+1))
    if not data:raise OSError('short response')
    n=os.pwrite(fd,data,pos)
    if n!=len(data):raise OSError('short write')
    pos+=n
    if (pos-start)%(32<<20)==0:print(time.strftime("%H:%M:%S"),idx,"received",pos-start,flush=True)
   return idx
  except Exception as e:
   print('retry',idx,repr(e),flush=True)
   if i==6:raise
   time.sleep(min(5,1+i))
  finally:
   if c:c.close()
total=(size+step-1)//step
with concurrent.futures.ThreadPoolExecutor(max_workers=6) as pool:
 for future in concurrent.futures.as_completed([pool.submit(chunk,i) for i in range(total) if i not in done]):
  k=future.result();done.add(k)
  with resume.open('a') as out:print(k,file=out)
  print(time.strftime('%H:%M:%S'),len(done),'/',total,'completed',k,flush=True)
os.fsync(fd);os.close(fd)
verify(tmp);tmp.rename(f);resume.unlink();print('verified',f)
