"""Pinned PLR110 diagnostic. All online operations are in roundtrip and collect."""
import json, hashlib, os, re, subprocess as sp, datetime as dt
from pathlib import Path


os.umask(0o077)
if not __debug__:
    raise SystemExit('Enable assertions')
BASE=Path(__file__).resolve().parent
NONCE=(BASE/'out/pending').read_text().strip()
assert re.fullmatch('[0-9a-f]{16}',NONCE)
OUT=BASE/'out'/NONCE
IMAGE=OUT/'boot.img'
MARKER='/sys/firmware/devicetree/base/chosen/unixnu,plr110-full74'
SDK=Path(os.environ.get('PLR_PLATFORM_TOOLS', str(Path.home()/'Library/Android/sdk/platform-tools')))
TARGET=['PLR110','OP6117L1','PLR110_17.0.1.200(CN01)','1']
PROPS=('ro.product.model','ro.product.device','ro.build.display.id','sys.boot_completed')
REFERENCE=BASE/'conf/anchors/mu-pass-56af9709f4047f63.json'
NAMES=['boot_a','init_boot_a','vendor_boot_a','abl_a','efisp']
def sha(data):
    return hashlib.sha256(data).hexdigest()
def now():
    return dt.datetime.now().astimezone().isoformat()
def read(p):
    return json.loads(p.read_text())
def write_new(path,record):
    with path.open('x') as f:
        json.dump(record,f,indent=2)
        f.write('\n')
INFO=read(OUT/'boot.json')
SHA=INFO['image_sha256']
def qualify():
    assert INFO['nonce']==NONCE and not INFO['diagnostic_return'] and INFO['marker']==MARKER
    assert (INFO['machine'],INFO['donor'],INFO['build'])==('PLR110','D74AP','22G100')
    assert INFO['stock_partition_sha256']==read(REFERENCE)['before_hashes']['boot_a']
    assert INFO['image_bytes']==IMAGE.stat().st_size<=805306368 and sha(IMAGE.read_bytes())==SHA
    assert not (OUT/'submitted.json').exists()
    return INFO
def call(app,*args,timeout=8,preserve_output=False):
    p=sp.run([SDK/app,*args],env={**os.environ,'ADB_LIBUSB':'1'},capture_output=True,timeout=timeout,text=not preserve_output)
    output=p.stdout+p.stderr
    return p.returncode,output if preserve_output else output.strip()
def connected():
    assert 'usb_backend: LIBUSB' in call('adb','server-status')[1]
    # A companion USB camera phone may be connected. Only ever issue device
    # commands to the exact previously qualified PLR110 on a USB transport.
    rc,rows=call('adb','devices','-l')
    if rc:raise RuntimeError('Cannot list ADB devices')
    anchor=read(BASE/'conf/anchors/mu-mmu-ad0c7ff4d93a9037.json')
    if anchor['requested_nonce']!='ad0c7ff4d93a9037':raise RuntimeError('USB reference mismatch')
    matches=[]
    for row in rows.splitlines():
        cols=row.split()
        if len(cols)<3 or cols[1]!='device' or not any(t.startswith('usb:') for t in cols[2:]):continue
        serial=cols[0]
        if not re.fullmatch('[a-zA-Z0-9_-]{5,64}',serial):continue
        if sha(('ad0c7ff4d93a9037'+serial).encode())==anchor['device_identity']:
            matches.append(serial)
    if len(matches)!=1:raise RuntimeError('No unique accepted PLR110 USB handset')
    return matches[0]
class Handset:
    def __init__(self,serial):
        self.serial=serial
    def adb(self,*args):
        rc,s=call('adb','-s',self.serial,*args,timeout=15)
        if rc:
            raise RuntimeError('USB ADB unavailable')
        return s
    def prop(self,k):
        return self.adb('shell','getprop',k)
    def system(self):
        assert connected()==self.serial==self.prop('ro.serialno')
        return [self.prop(k) for k in PROPS]
    def identity(self):
        return sha((NONCE+self.serial).encode())
    def boot(self):
        value=self.adb('shell','cat','/proc/sys/kernel/random/boot_id')
        assert re.fullmatch('[a-f0-9]{8}(?:-[a-f0-9]{4}){3}-[a-f0-9]{12}',value)
        return sha(value.encode())
    def hashes(self):
        values=self.adb('shell','sha256sum',*['/dev/block/by-name/'+k for k in NAMES]).splitlines()
        assert len(values)==len(NAMES)
        result={}
        for k,v in zip(NAMES,values):
            h,p=v.split()
            assert re.fullmatch('[a-f0-9]{64}',h) and p=='/dev/block/by-name/'+k
            result[k]=h
        return result
    def raw(self):
        return sp.check_output([SDK/'adb','-s',self.serial,'exec-out','cat',MARKER],
            env={**os.environ,'ADB_LIBUSB':'1'},timeout=12,stderr=sp.DEVNULL)
    def absent(self):
        return self.adb('shell','if [ -d /sys/firmware/devicetree/base/chosen ] && [ ! -e '+MARKER+' ]; then echo absent; fi')=='absent'
