"""Create a private UniXNU RAM FAT volume with this build's validated ADT and driver."""
from pathlib import Path as P
import hashlib,os,json,sys,tomllib,tempfile,subprocess as sp,shutil
if not __debug__:raise RuntimeError('assertions required')
os.umask(0o077)
d=P(__file__).resolve().parent
root=d.parents[1]
port=root/'port-full74'
local=d.parent/'payload'/'mtools-4.0.50'
os.environ['PATH']=str(local)+os.pathsep+os.environ['PATH']
os.environ['MTOOLSRC']='/dev/null'
os.environ['TZ']='UTC'
scripts=port/'UniXNU/scripts'
rev='137740473de6ce9026484f69eb3c5d1703cf77ee'
for path in ['unixnu/payload.py','bundle-ipsw-trust.py']:
    assert (scripts/path).read_bytes()==sp.check_output(['git','-C',root/'work/ios18/ci','show',rev+':scripts/'+path])
sys.path.insert(0,str(scripts))
from unixnu.payload import write_volume,check_args,EPOCH,check_native_root
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def read(p):return json.loads(p.read_text())
loader=read(port/'loader.json')
state=read(port/'collection.json')
kernel=root/read(port/'collection.json')['file']
adt=port/'plr110.adt'
assert sha(kernel)==state['sha256']==loader['kernel']
assert sha(adt)==read(port/'native.json')['adt']['sha256']==loader['adt']
args=tomllib.loads((port/'device/board.toml').read_text())['payload']['kernel_args']
check_native_root(kernel,args)
base_args=['-v', 'use_contiguous_hint=0', 'cpus=8', 'smp=1', 'armcpu-spi-ipi=1', 'armcpu-self-ipi=1', 'armcpu-edge=1', 'plr-a829=1', 'pmgr=2', 'plr-gop-owner=1', 'plr-boot-gop=1', 'offline-legacy-phase=4', 'offline-legacy-register=1', 'offline-legacy-gop=1', 'offline-legacy-pm=1', 'offline-legacy-validate=1', 'offline-legacy-cpu-present=1', 'aks=1', 'plr-restart=120']
# Optional, reversible PLR110-only display and fuel gauge settings.
optional=['plr-same-build=1','plr-fb-wc=1','plr-keep-awake=1','ace6t-battery=1']
assert args==base_args+[v for v in optional if v in args]
assert 'plr-keep-awake=1' not in args or 'plr-same-build=1' in args
if 'plr-same-build=1' in args:
    seed=root/'packages/d74ap/data'
    info=read(seed/'seed.json')
    template=read(seed/'template.json')
    assert info['build']=='22G100' and info['source_sha256']==read(d.parent/'island/volumes.json')['OS']['image_sha256']
    assert info['packed']['encoded_sha256']==sha(seed/'data.dbr')==read(d.parent/'island/data.json')['seed_sha256']
    assert template['mobile/Library/Preferences']['uid']==501
    assert not {'datamigrator/migrate','mobile/Library/Preferences/com.apple.migration.plist'}.intersection(template)
# 22G100 watchdogd opens /dev/console for its own INFO and ERROR messages.
# Its serial queue is asynchronous. No change to the monitoring policy.
args.append('wdt_logging=2')
# Keep the last desktop-only candidate intact while qualifying the same
# handset's optional physical controller on the full boot path.
if os.environ.get('PLR_TOUCH_IMAGE')=='1':
    assert b'PLR SPI4 board grant=' in kernel.read_bytes()
    args.append('plr-spi4=1')
line=check_args(args)
with tempfile.TemporaryDirectory(dir=d) as tmp:
    temp=P(tmp)
    stage=temp/'stage'
    files=stage/'EFI/UniXNU/Payloads'
    files.mkdir(parents=True)
    trust=temp/'bundle'
    sp.run([sys.executable,scripts/'bundle-ipsw-trust.py',trust,*loader['trust_modules']['inputs']],check=True)
    assert sha(trust)==loader['trust_modules']['bundle_sha256'] and read(temp/'bundle.json')['modified'] is False
    for name,src in {'kernel.macho':kernel,'kernel.macho.adt':adt,'kernel.macho.trustcache':trust}.items():
        shutil.copyfile(src,files/name)
    config=files.parent/'unixnu.toml'
    config.write_text(f'''version = 1
[boot]
timeout = 0
default = "xnu"
[kits]
autoload = false
[[entry]]
id = "xnu"
title = "PLR110 22G100"
type = "xnu"
path = "Payloads/kernel.macho"
args = "{line}"
[[entry]]
id = "reset"
title = "Restart"
type = "action"
action = "reset"
''')
    for f in [stage,*stage.rglob('*')]:os.utime(f,(EPOCH,EPOCH))
    img=temp/'plr110-fat.img'
    write_volume(stage,img,'UNIXNU',128)
    extracted=temp/'read'
    extracted.mkdir()
    sp.run([local/'mcopy','-i',img,'-s','::/EFI',extracted],check=True)
    def contents(folder):return {str(p.relative_to(folder)):sha(p) for p in folder.rglob('*') if p.is_file()}
    hashes=contents(extracted)
    assert len(hashes)==4 and contents(stage)==hashes
    path=extracted/'EFI/UniXNU'
    cfg=tomllib.loads((path/'unixnu.toml').read_text())
    assert cfg['boot']['default']==cfg['entry'][0]['id'] and 'driver' not in cfg
    assert cfg['entry'][0]['args'].split()==args
    assert (path/cfg['entry'][0]['path']).read_bytes()==kernel.read_bytes()
    assert not (path/'Payloads/DarwinBoot.efi').exists()
    report=dict(sha256=sha(img),bytes=img.stat().st_size,files=hashes,unixnu=rev,kernel_args=args,contents_verified=True,
                external_segments=38,driver_source="firmware volume",full_firmware=False,fastboot_image=False,hardware_tested=False)
    assert report['bytes']==128*1024*1024 and report['bytes']<805306368
    img.replace(d/'plr110-fat.img')
    (d/'payload.json').write_text(json.dumps(report,indent=2)+'\n')
    print(report)
