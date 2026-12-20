"""Use the stock UniXNU VerifiedRoot and the existing project reader for D74AP."""
from audit import PROJECT,HERE,sha256_file,write
from pathlib import Path
import concurrent.futures, ctypes, hashlib, json, os, re, subprocess as sp, sys, time, uuid
from unixnu import root_policies
if not __debug__: raise RuntimeError('Assertions required')
os.environ['PATH']='/opt/local/bin:/usr/bin:/bin:/usr/sbin:/sbin'
VR=PROJECT/'work/board/ramroot/VerifiedRoot/tools'
HOST=Path(__file__).resolve().parent/'host'
BASE=PROJECT/'packages/d74ap'
cache=BASE/'ipsw/22G100'
policy=BASE/'policies'
output=BASE/'ramroot'
build=HERE/'host'
for d in [build,policy,output]: d.mkdir(mode=0o700,exist_ok=True)
images=json.loads((HERE/'volumes.json').read_text())
assert {k:v['image_sha256'] for k,v in images.items()}=={'OS':'7c71d87a4b9c83ee759b9c62868483e7aa48645c6805146f6659e0c20bfe5834','SystemOS':'b430f1abd2a44657dd54b7f3ec5a23603a69692f66fa8f7c9489602a768fda8a'}
assert all(x['dmg_matches_manifest'] and x['image_bytes']%131072==0 for x in images.values())
lib=build/'verified-root.dylib'
def run(*args,**kw):sp.run(list(args),check=True,**kw)
def policies():
    private=policy/'local-owner.pem'
    public=policy/'local-owner-public.pem'
    if not private.exists():
        assert not any(policy.iterdir())
        run('openssl','genpkey','-algorithm','RSA','-pkeyopt','rsa_keygen_bits:3072','-out',private,stderr=sp.DEVNULL)
    assert private.is_file() and not private.is_symlink() and private.stat().st_mode&0o077==0
    if not public.exists():
        run('openssl','pkey','-in',private,'-pubout','-out',public)
    run('clang','-O2','-dynamiclib','-I/opt/local/include','-I'+str(VR.parent/'include'),VR.parent/'src/verified_root.c',VR.parent/'tests/openssl_provider.c','-L/opt/local/lib','-lcrypto','-o',lib,cwd=HOST)
    def make(name):
        row=images[name]
        folder=policy/name
        raw=cache/(name+'.raw.dmg')
        header=folder/'manifest.header.bin'
        assert raw.stat().st_size==row['image_bytes'] and sha256_file(raw)==row['image_sha256']
        if not header.exists():
            run(sys.executable,'-B',VR/'manifest.py','--image',raw,'--private-key',private,'--public-key',public,
                '--volume-uuid',row['volume_uuid'],'--generation','1','--output',folder,stdout=sp.DEVNULL)
            run(sys.executable,'-B',VR/'verify_image.py','--library',lib,'--manifest',folder/'manifest.bin',
                '--trusted-key',folder/'trusted-key.bin','--image',raw,'--volume-uuid',row['volume_uuid'],
                '--minimum-generation','1','--output',folder/'verification.json')
            with (folder/'manifest.bin').open('rb') as src: header.write_bytes(src.read(544))
        root_policies.validate(folder,row['image_sha256'],row['volume_uuid'],ctypes.CDLL(str(lib)),full=True)
        print(name,'owner manifest and all blocks verified')
    with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:list(pool.map(make,images))
    anchors={sha256_file(policy/name/'trusted-key.bin') for name in images}
    assert len(anchors)==1
    return anchors.pop()
def build_tool(anchor):
    prefix=(HOST/'policy22.hpp').read_text().split('const Reference refs[]=')[0]
    refs=[]
    for name in ['OS','SystemOS']:
        entry=images[name]
        header=sha256_file(policy/name/'manifest.header.bin')
        refs.append('{"%s","%s","%s","%s",%dULL}'%(name,header,entry['image_sha256'],uuid.UUID(entry['volume_uuid']).hex,entry['image_bytes']))
    (build/'policy22.hpp').write_text(prefix+'const Reference refs[]={\n'+',\n'.join(refs)+'\n};\n')
    src=(HOST/'archive22.cpp').read_text()
    old='@ANCHOR@'
    assert src.count(old)==1
    (build/'archive22.cpp').write_text(src.replace(old,anchor))
    for mode in ('pack','read'):
        run('clang++','-std=c++17','-O2','-Wall','-Wextra','-Werror','-I'+str(HOST),'-I'+str(VR.parent/'include'),'-I'+str(PROJECT/'work/board/pinned/ShengUfs'),
            '-I/opt/local/include',*(['-DREADER_ONLY'] if mode=='read' else []),build/'archive22.cpp',lib,'-L/opt/local/lib','-lzstd','-lcrypto','-o',build/(mode+'74'))
    write('policy.json',{'origin':'local owner integrity for the two unchanged Apple disk images','anchor_sha256':anchor,
            'source_sha256':sha256_file(HOST/'archive22.cpp'),'compiled_source_sha256':sha256_file(build/'archive22.cpp')})
def pack(name):
    row=images[name]
    result='compact-'+name+'.json'
    if not (HERE/result).exists():
        start=time.monotonic()
        print('level 15 seekable compression',name)
        with (cache/(name+'.raw.dmg')).open('rb') as fd:
            info=json.loads(sp.check_output([build/'pack74',policy,name,'15'],stdin=fd,cwd=output,text=True))
        info['elapsed_seconds']=round(time.monotonic()-start,2)
        info['proof_sha256']=sha256_file(output/info['directory']/'root.vroot')
        write(result,info)
    info=json.loads((HERE/result).read_text())
    assert info['level_requested']==15 and info['signed_table_matches'] and info['sha256']==row['image_sha256']
    assert info['raw_bytes']==info['sequential_readback_bytes']==row['image_bytes']
    assert info['random_reads_including_edges']==2048 and info['proof_sha256']==sha256_file(policy/name/'manifest.bin')
    print(name,info)
if __name__=='__main__':
    build_tool(policies())
    with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:list(pool.map(pack,images))
