"""Read the pinned D74AP package with the local UniXNU library. No device I/O."""
import hashlib, json, os, re, struct, subprocess as sp, sys, tomllib
from pathlib import Path
from types import SimpleNamespace
KIT = Path(__file__).resolve().parent
PROJECT = KIT.parents[1]
HERE = PROJECT/'work/island'
if not __debug__: raise RuntimeError('Assertions required')
HERE.mkdir(parents=True,exist_ok=True,mode=0o700)
pins=json.loads((KIT/'inputs.json').read_text())
os.environ['PATH']=str(PROJECT/'work/bin')+os.pathsep+os.environ['PATH']
UP = PROJECT / 'work/ios18/ci'
os.chdir(PROJECT)
os.umask(0o077)
sys.path.insert(0,str(UP/'scripts'))
from unixnu import ipsw
from unixnu.util import sha256_file

def write(name,obj):
    dest = HERE/name
    stage = dest.with_suffix('.tmp')
    stage.write_text(json.dumps(obj,indent=2)+'\n')
    stage.replace(dest)

def load():
    if not __debug__: raise RuntimeError('Assertions required')
    source = dict(sha256sum=pins['sha256'],filesize=pins['bytes'])
    archive=PROJECT/'packages'/pins['archive']
    assert archive.is_file() and archive.stat().st_size==source['filesize']
    cfg=dict(product='iPhone15,3',device_class='d74ap',chip_id=0x8120,board_id=14,version='18.6.2',build='22G100',sha256={Path(x['path']).name:x['sha256'] for x in pins['components'].values()})
    ctx=SimpleNamespace(board={'ipsw':cfg},out_root=PROJECT/'packages/d74ap')
    p=ipsw.Ipsw(ctx,spec=str(archive))
    assert not p.remote
    assert p.manifest['SupportedProductTypes']==[cfg['product']]
    return archive,source,ctx,p

def entries(kc):
    data=kc.read_bytes()
    magic,cpu,subtype,kind,ncmds,sz,flags,reserved=struct.unpack_from('<8I',data)
    assert (magic,cpu,subtype&255,kind)==(0xfeedfacf,0x100000c,2,12)
    darwin=re.search(rb'Darwin Kernel Version [ -~]{8,300}',data)[0].decode()
    assert '11417.140.69' in darwin
    pos=32
    members={}
    for _ in range(ncmds):
        op,n=struct.unpack_from('<II',data,pos)
        assert n>=8 and pos+n<=32+sz
        if op==0x80000035:
            va,off,string=struct.unpack_from('<QQI',data,pos+8)
            assert 32<=string<n and data[off:off+4]==bytes.fromhex('cffaedfe')
            key=data[pos+string:pos+n].split(b'\0')[0].decode()
            assert key not in members
            members[key]={'address':hex(va),'offset':hex(off)}
        pos+=n
    assert pos==32+sz and 'com.apple.kernel' in members
    return darwin,members

def main():
    archive,source,ctx,p=load()
    sha=sha256_file(archive)
    assert sha==source['sha256sum']
    print('D74AP archive SHA-256 verified',sha)
    early=pins['components']
    report=dict(archive=archive.name,bytes=archive.stat().st_size,sha256=sha,identity=ctx.board['ipsw'],components={})
    for key in ['KernelCache','DeviceTree','StaticTrustCache','Cryptex1,SystemTrustCache','Cryptex1,SystemOS','OS']:
        f=p.extract(key)
        with f.open('rb') as fd: digest=hashlib.file_digest(fd,'sha384').hexdigest()
        assert p.member(key)==early[key]['path'] and p.identity['Manifest'][key]['Digest'].hex()==early[key]['manifest_digest']
        record=json.loads(f.with_suffix(f.suffix+'.json').read_text())
        assert record['member']==p.member(key) and record['source']=='local' and record['size']==f.stat().st_size
        same=digest==early[key]['manifest_digest']
        if not same and not key.endswith('OS'): raise ValueError(f'{key} component SHA-384 mismatch')
        report['components'][key]=dict(path=p.member(key),size=f.stat().st_size,sha256=record['sha256'],sha384=digest,
            manifest_digest=early[key]['manifest_digest'],file_sha384_matches_manifest=same)
        print(key, f.stat().st_size, 'verify plain DMG in volumes.py' if key.endswith('OS') else 'manifest SHA384 OK')
        assert sha256_file(f)==early[key]['sha256']==record['sha256']
        if key=='DeviceTree':
            with (HERE/'dtree.json').open('wb') as out:
                sp.run(['ipsw','dtree','--json',f],stdout=out,check=True)
            assert json.loads((HERE/'dtree.json').read_text())
        if key=='KernelCache':
            kc=ipsw.kernelcache(ctx,p)
            darwin,members=entries(kc)
            assert sha256_file(kc)==pins['kernelcache_sha256']
            report.update(kernelcache_sha256=pins['kernelcache_sha256'],darwin=darwin,filesets=len(members))
            write('members.json',members)
    write('audit.json',report)

if __name__=='__main__':main()
