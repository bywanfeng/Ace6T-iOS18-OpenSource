"""Generate the PLR firmware manifest and optional read-only local staging files."""
import sys,os,hashlib,json,subprocess as sp,re,tempfile
from pathlib import Path as P
if not __debug__:raise SystemExit('Assertions required')
import uuid
os.umask(0o077)
root=P(__file__).resolve().parents[2]
d=root/'work/fw-d74'
d.mkdir(parents=True,exist_ok=True)
out=d/'out'
out.mkdir(exist_ok=True)
stage='--stage' in sys.argv
assert set(sys.argv[1:])<={'--stage'}
pkg=root/'packages/d74ap/ramroot'
data=json.loads((root/'work/island/data.json').read_text())
vol=json.loads((root/'work/island/volumes.json').read_text())
sys.path.insert(0,str(root/'work/board/pinned/DarwinBoot/Test'))
from packed_ramdisk import regions
seed=root/'packages/d74ap/data/data.dbr'
blob=seed.read_bytes()
assert len(blob)==data['seed_bytes'] and hashlib.sha256(blob).hexdigest()==data['seed_sha256']
logical,seed_extents=regions(blob)
assert logical==2<<30 and data['source_image_sha256']==vol['OS']['image_sha256']
rows=[]
def add(f,off,n,sha):
    assert f.is_file() and not f.is_symlink() and 0<=off<f.stat().st_size and 0<n<=256<<20 and off+n<=f.stat().st_size
    assert len(bytes.fromhex(sha))==32
    rows.append(dict(slot=len(rows),file='V%02d.BIN'%len(rows),n=n,sha256=sha,source=str(f.relative_to(root)),offset=off))
add(seed,0,len(blob),data['seed_sha256'])
vlist=json.loads((root/'work/island/segments.json').read_text())
assert [v['volume'] for v in vlist]==['SystemOS','OS']
for v in vlist:
    ref=vol[v['volume']]
    assert v['uuid']==ref['volume_uuid'] and v['image_sha256']==ref['image_sha256'] and len(v['pieces'])=={'SystemOS':6,'OS':27}[v['volume']]
    for piece in [v['index'],v['proof'],*v['pieces']]:
        f=pkg/v['source']/('root.vroot' if piece is v['proof'] else 'root.zst')
        add(f,piece['offset'],piece['n'],piece['sha256'])
assert len(rows)==38
memory=json.loads((root/'work/island/memory.json').read_text())
assert memory['source']=='D74AP 22G100 measured archives'
assert memory['transport_bytes']==sum(r['n'] for r in rows)
assert memory['efi_blocks']==sum((r['n']+4194303)//4194304 for r in rows)
assert memory['usb_blocks']==sum((r['n']+1048575)//1048576 for r in rows)
assert memory['input_count']==len(rows) and memory['span_count']==len(rows)+2
assert memory['xnu_bytes']==4<<30
assert memory['reserved']==memory['total']-memory['xnu_bytes']
# Sizing model only. Replay.hpp later replaces these intervals with the
# actual C allocator's independent result before running any transfer.
offset=16384+memory['xnu_bytes']
sizes=[(r['n']+16383)&~16383 for r in rows]+[4<<20,256<<20]
extents=[]
for size in sizes:
    extents.append('{%dULL,%dULL}'%(offset,size))
    offset+=size
assert offset==16384+memory['total'] and offset+(4<<20)<=memory['pool_bytes']
(out/'Relative.inc').write_text('constexpr Interval modelWindow={16384ULL,4294967296ULL};\nconstexpr Interval model[]={\n'+',\n'.join(extents)+'\n};\n')
plans=(root/'work/island/host/plans.c').read_text()
for r in rows[1:]:
    literal=','.join('0x%02x'%i for i in bytes.fromhex(r['sha256']))
    assert re.search(r'\{'+str(r['n'])+r'U,\d+U,\d+U,\{'+literal+r'\}\}',plans),r['slot']
tbl=['/* Derived from the verified 22G100 RAM volume plans. */','static const PlrSpec PlrSpecs[PLR_FW_COUNT]={']
for r in rows:
    tbl.append('{%du,%du,{%s}},'%(r['n'],(r['n']+16383)&~16383,','.join('0x%02x'%i for i in bytes.fromhex(r['sha256']))))
tbl+=['{0,4u<<20,{0}},{0,256u<<20,{0}}','};']
(out/'PlrSpecs.inc').write_text('\n'.join(tbl)+'\n')
(out/'media.json').write_text(json.dumps(rows,indent=2)+'\n')
def literal(hexstr):
    return ','.join('0x%02x'%i for i in bytes.fromhex(hexstr))
header=P(__file__).with_name('PlrVolatileInput.hpp.in').read_text()
header=header.replace('@SIZE@',str(len(blob))).replace('@PAGES@',str(sum(len(buf)//4096 for _,buf in seed_extents)))
header=header.replace('@UUID@',literal(uuid.UUID(data['seed_uuid']).hex)).replace('@SHA@',literal(data['seed_sha256']))
driver=root/'work/island/driver'
driver.mkdir(exist_ok=True)
(driver/'PlrVolatileInput.hpp').write_text(header)
if stage:
    dest=out/'media/PLR110'
    dest.mkdir(mode=0o700,parents=True,exist_ok=True)
    for r in rows:
        target=dest/r['file']
        if target.exists():
            assert not target.is_symlink() and target.is_file() and (target.stat().st_mode&0o777)==0o400 and target.stat().st_size==r['n']
            with target.open('rb') as f:assert hashlib.file_digest(f,'sha256').hexdigest()==r['sha256']
            continue
        with tempfile.NamedTemporaryFile(dir=dest,delete=False) as partial:
            with (root/r['source']).open('rb') as f:
                f.seek(r['offset'])
                h=hashlib.sha256()
                left=r['n']
                while left:
                    data=f.read(min(4<<20,left))
                    assert data
                    h.update(data)
                    partial.write(data)
                    left-=len(data)
        if h.hexdigest()!=r['sha256']:
            P(partial.name).unlink()
            raise RuntimeError(r['file'])
        os.chmod(partial.name,0o400)
        os.replace(partial.name,target)
    assert set(f.name for f in dest.iterdir())==set(i['file'] for i in rows)
print('PLR110 firmware input table: 38 files,',sum(r['n'] for r in rows),'bytes, local staging',stage)
