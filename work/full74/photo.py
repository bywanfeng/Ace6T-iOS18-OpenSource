"""Read one explicitly named boot photo on the companion handset. No listing."""
from pathlib import Path
import subprocess as sp,os,re,sys,time
from bootlog import D
os.umask(0o077)
if len(sys.argv)!=2 or not re.fullmatch(r'IMG_[0-9]{8}_[0-9]{6}(?:\.jpg)?',sys.argv[1]):raise SystemExit('IMG_YYYYMMDD_HHMMSS')
name=sys.argv[1].split('.')[0]+'.jpg'
folder=D/'logs/panel'
folder.mkdir(parents=True,exist_ok=True)
dest=folder/name
if dest.exists():raise SystemExit('already copied: '+str(dest))
adb=Path(os.environ.get('PLR_PLATFORM_TOOLS', str(Path.home()/'Library/Android/sdk/platform-tools')))/'adb'
def call(*args):
    return sp.run([adb,*args],env={**os.environ,'ADB_LIBUSB':'1'},capture_output=True,timeout=18)
if b'usb_backend: LIBUSB' not in call('server-status').stdout:raise SystemExit('libusb not active')
last=None
for tick in range(180):
    rows=call('devices','-l').stdout.decode().splitlines()[1:]
    state=[r.split()[1] for r in rows if len(r.split())>1]
    if state!=last:print('ADB',state,flush=True);last=state
    for row in rows:
        if 'model:23049RAD8C' not in row or 'device:marble' not in row or 'usb:' not in row or row.split()[1]!='device':continue
        ident=row.split()[0]
        for sub in ['Camera/','']:
            src='/sdcard/DCIM/'+sub+name
            if call('-s',ident,'shell','test','-f',src).returncode:continue
            tmp=dest.with_suffix('.part')
            if call('-s',ident,'pull',src,str(tmp)).returncode:continue
            if not tmp.is_file() or tmp.stat().st_size>64*1024*1024 or tmp.open('rb').read(2)!=b'\xff\xd8':raise SystemExit('invalid JPEG')
            tmp.replace(dest)
            print('copied',src,dest.stat().st_size,flush=True)
            sp.run(['sips','--resampleHeightWidthMax','1920',dest,'--out',dest.with_suffix('.preview.jpg')],check=True,stdout=sp.DEVNULL)
            raise SystemExit
    time.sleep(1.5)
raise SystemExit('companion not ready')
