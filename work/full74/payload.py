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
# Validate real invariants (no duplicates, dependency ordering) instead of
# locking the exact argument list/order.
assert args and len(args)==len(set(args)), f'duplicate/empty kernel_args: {args}'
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
    blob=kernel.read_bytes()
    assert b'PLR SPI4 board grant=' in blob
    assert b'ACE6T_BUTTONS:' in blob
    assert b'PLR S3910 edge wrapper installed' in blob
    args.extend(['plr-spi4=1','ace6t-buttons=1'])
    if read(d/'addon-stage/userspace-trust.json').get('local_ui'):
        assert b'PLR uilag v1' in blob
        args.append('plr-ui-lag=1')
if os.environ.get('PLR_A829_UC')=='1' and 'plr-a829-uc=1' not in args:
    blob=kernel.read_bytes()
    assert b'ACE6T_GPU user service published' in blob
    args.append('plr-a829-uc=1')
# The PLR110 platform clock otherwise falls back to the XNU build date.
import time
utc=int(time.time())
assert 1704067200 <= utc <= 2147483647
args.append(f'plr-utc={utc}')
line=check_args(args)
assert len(line.encode('ascii')) < 1024
with tempfile.TemporaryDirectory(dir=d) as tmp:
    temp=P(tmp)
    stage=temp/'stage'
    files=stage/'EFI/UniXNU/Payloads'
    files.mkdir(parents=True)
    trust=temp/'bundle'
    sp.run([sys.executable,scripts/'bundle-ipsw-trust.py',trust,*loader['trust_modules']['inputs']],check=True)
    assert sha(trust)==loader['trust_modules']['bundle_sha256'] and read(temp/'bundle.json')['modified'] is False
    owner_hashes=[]
    trust_jsons=sorted((d/'addon-stage').glob('*-trust.json'))
    for tj in trust_jsons:
        info=read(tj)
        for digest in info.get('cdhashes',{}).values():
            assert isinstance(digest,str) and len(digest)==40
            bytes.fromhex(digest)
            owner_hashes.append(digest.lower())
    owner_hashes=sorted(set(owner_hashes))
    trust_for_payload=trust
    if owner_hashes:
        trust_for_payload=temp/'bundle-owner'
        sp.run([sys.executable,scripts/'trust-append-module.py',trust,trust_for_payload,*owner_hashes],check=True)
        # Structurally validate like DarwinBoot-PLR.c ValidTrustCaches.
        tb=trust_for_payload.read_bytes()
        import struct
        tc_count,=struct.unpack_from('<I',tb,0)
        assert tc_count==3
        original_cdhashes=set()
        actual_owner=[]
        for idx in range(tc_count):
            start,=struct.unpack_from('<I',tb,4+4*idx)
            end=struct.unpack_from('<I',tb,8+4*idx)[0] if idx+1<tc_count else len(tb)
            assert start>=4+4*tc_count and (start&3)==0 and end<=len(tb) and end-start>=24
            ver,=struct.unpack_from('<I',tb,start)
            cnt,=struct.unpack_from('<I',tb,start+20)
            assert ver==2 and end-start==24+cnt*24
            for e in range(cnt):
                at=start+24+e*24
                assert 1<=tb[at+20]<=4
                if idx==tc_count-1:actual_owner.append(tb[at:at+20].hex())
                else:original_cdhashes.add(tb[at:at+20].hex())
                assert e==0 or tb[at-24:at-4]<tb[at:at+20]
        assert actual_owner==owner_hashes
    trust_sha=sha(trust_for_payload)
    addon=temp/'plr110.gpuaddon'
    sp.run([sys.executable,port/'device/scripts/make-plr-addon.py','--output',addon,'--root',root],check=True)
    addon_sha=sha(addon)
    addon_bytes=addon.stat().st_size
    sys.path.insert(0,str(port/'device/scripts'))
    from plr_addon_verify import verify as verify_addon
    addon_checks=verify_addon(addon.read_bytes(),d/'addon-stage',owner_hashes)
    if os.environ.get('PLR_VOICE_HAL') == '1':
        from plr_voice_hal import CDHASH
        assert owner_hashes and CDHASH in original_cdhashes and CDHASH not in owner_hashes
    print('verified PLR110 addon:',addon_checks)
    for name,src in {'kernel.macho':kernel,'kernel.macho.adt':adt,'kernel.macho.trustcache':trust_for_payload,'kernel.macho.gpuaddon':addon}.items():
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
    assert len(hashes)==5 and contents(stage)==hashes
    path=extracted/'EFI/UniXNU'
    cfg=tomllib.loads((path/'unixnu.toml').read_text())
    assert cfg['boot']['default']==cfg['entry'][0]['id'] and 'driver' not in cfg
    assert cfg['entry'][0]['args'].split()==args
    assert (path/cfg['entry'][0]['path']).read_bytes()==kernel.read_bytes()
    assert not (path/'Payloads/DarwinBoot.efi').exists()
    report=dict(sha256=sha(img),bytes=img.stat().st_size,files=hashes,unixnu=rev,kernel_args=args,contents_verified=True,
                gpuaddon_sha256=addon_sha,gpuaddon_bytes=addon_bytes,gpuaddon_checks=addon_checks,
                trust_bundle_sha256=trust_sha,owner_cdhashes=owner_hashes,
                external_segments=38,driver_source="firmware volume",full_firmware=False,fastboot_image=False,hardware_tested=False)
    assert report['bytes']==128*1024*1024 and report['bytes']<805306368
    shutil.copyfile(addon,d/'plr110.gpuaddon')
    img.replace(d/'plr110-fat.img')
    (d/'payload.json').write_text(json.dumps(report,indent=2)+'\n')
    print(report)
