"""Process only Apple public restore images. Initial AEA access may require network. Never attach a volume."""
from audit import HERE, PROJECT, pins, load, sha256_file, write
from unixnu import udif
import hashlib, json, os, subprocess as sp, sys, concurrent.futures

proof=json.loads((HERE/'audit.json').read_text())
def read_volume(name):
    arch,info,ctx,p=load()
    assert info['sha256sum']==proof['sha256']
    k='OS' if name=='OS' else 'Cryptex1,SystemOS'
    rec=proof['components'][k]
    assert p.member(k)==rec['path'] and rec['path'].endswith('.dmg.aea')
    assert sha256_file(p.cache/rec['path'])==rec['sha256']
    cfg=ctx.board['ipsw']
    cfg['sha256']={rec['path']:rec['sha256']}
    dmg=p.disk_image(k)
    assert dmg.parent==p.cache and dmg.name==rec['path'][:-4]
    image=udif.Image(dmg)
    raw=p.cache/(name+'.raw.dmg')
    if not raw.exists():
        if image.chunks is None: os.link(dmg,raw)
        else:
            stage=raw.with_suffix('.cdr')
            if not stage.exists():
                sp.run(['/usr/bin/hdiutil','convert',dmg,'-format','UDTO','-o',stage,'-quiet'],check=True)
            assert stage.stat().st_size==image.size
            stage.rename(raw)
    assert raw.stat().st_size==image.size
    probe=PROJECT/'work/board/pinned/UniXNU-ace6t-ios27/probes/audit-apfs-image.py'
    report=HERE/(name+'.json')
    sp.run([sys.executable,'-B',probe,raw,report],stdout=sp.DEVNULL,check=True)
    obj=json.loads(report.read_text())
    assert obj['block_size']==4096 and obj['scan_bytes']==obj['bytes']==image.size
    ids={e['uuid'] for e in obj['checksum_valid_volume_superblocks']}
    assert len(ids)==1
    identity=ids.pop()
    with dmg.open('rb') as fd: dmg_sha384=hashlib.file_digest(fd,'sha384').hexdigest()
    result=dict(image_bytes=image.size,image_sha256=obj['sha256'],volume_uuid=identity,
        dmg_sha384=dmg_sha384,
        dmg_matches_manifest=dmg_sha384==rec['manifest_digest'],dmg_name=dmg.name,
        superblocks=len(obj['checksum_valid_volume_superblocks']),device_mounted=False)
    assert result['dmg_matches_manifest']
    assert all(result[k]==val for k,val in pins['volumes'][name].items())
    print(name,result)
    return name,result
if __name__=='__main__':
    with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
        write('volumes.json',dict(pool.map(read_volume,['SystemOS','OS'])))
