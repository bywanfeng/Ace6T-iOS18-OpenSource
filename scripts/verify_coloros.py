"""Verify AOSP OTA signatures against PLR110's own public OTA certificates, offline."""
import hashlib, os, zipfile, json, sys, struct, subprocess, lzma,bz2,io,ast
from pathlib import Path as P
os.chdir(P(__file__).resolve().parents[1])
sys.path.insert(0,'work')
from update_metadata_pb2 import DeltaArchiveManifest,Signatures,InstallOperation
if not __debug__:raise SystemExit('integrity checks require Python without -O')
os.umask(0o077)
src=P('work/payload_dumper.py').read_bytes()
assert hashlib.sha256(src).hexdigest()=='e51f525db97b91ce9be40740a09394f4cd32c81dbbe40d89ae3633dfa5afe233'
# Import just the reviewed local codec function from vm03/payload_dumper, no HTTP or delta dependencies.
# AOSP schema here predates the ZSTD enum. No ZSTD op occurs in this OTA.
src=src.replace(b'op.type == op.ZSTD:',b'hasattr(op, "ZSTD") and op.type == op.ZSTD:')
func=next(n for n in ast.parse(src).body if isinstance(n,ast.FunctionDef) and n.name=='data_for_op')
exec(compile(ast.Module(body=[func],type_ignores=[]),'vm03/data_for_op','exec'))
m=json.loads(P('work/ram/ota/metadata-public.json').read_text())
d=P('work/ota-verify');d.mkdir(exist_ok=True)
path=P('packages')/m['name']
early='--metadata' in sys.argv
if early and not path.exists():path=P(str(path)+'.partial')
f=path.open('rb')
if early: offset=61
else:
 assert path.stat().st_size==m['filesize']
 z=zipfile.ZipFile(path)
 entry=z.getinfo('payload.bin')
 assert entry.compress_type==0
 f.seek(entry.header_offset+26);offset=entry.header_offset+30+sum(struct.unpack('<HH',f.read(4)))
f.seek(offset);hdr=f.read(24);magic,v,l,s=struct.unpack('>4sQQI',hdr)
assert magic==b'CrAU' and v==2 and l<1<<24 and s<8192
meta=hdr+f.read(l);sig=f.read(s)
start=f.tell();p=DeltaArchiveManifest.FromString(meta[24:])
certs=zipfile.ZipFile('device/otacerts.zip')
def verify(digest,signature):
 for cert in ['local_OTA.x509.pem','online_OTA.x509.pem']:
  pub=subprocess.check_output(['openssl','x509','-pubkey','-noout'],input=certs.read(cert))
  (d/'pub.pem').write_bytes(pub)
  for row in Signatures.FromString(signature).signatures:
   (d/'sig').write_bytes(row.data[:row.unpadded_signature_size or len(row.data)])
   res=subprocess.run(['openssl','pkeyutl','-verify','-pubin','-inkey',str(d/'pub.pem'),'-sigfile',str(d/'sig'),'-pkeyopt','digest:sha256'],input=digest,capture_output=True)
   if res.returncode==0:return cert
 raise RuntimeError('no matching OTA public certificate')
audit={'metadata_signed_by':verify(hashlib.sha256(meta).digest(),sig),'partition_count':len(p.partitions),'minor':p.minor_version,'old_partition_count':sum(r.HasField('old_partition_info') for r in p.partitions),'ops':sorted(set(InstallOperation.Type.Name(o.type) for r in p.partitions for o in r.operations))}
print(audit,flush=True)
if not early:
 assert entry.file_size==len(meta)+s+p.signatures_offset+p.signatures_size
 from base64 import b64encode
 props=dict(x.split('=',1) for x in z.read('payload_properties.txt').decode().splitlines() if '=' in x)
 assert props['METADATA_HASH']==b64encode(hashlib.sha256(meta).digest()).decode()
 signed=hashlib.sha256(meta);payload=hashlib.sha256(meta+sig)
 f.seek(start);left=p.signatures_offset
 while left:
  data=f.read(min(8<<20,left));assert data
  left-=len(data);signed.update(data);payload.update(data)
 end_sig=f.read(p.signatures_size);payload.update(end_sig)
 assert props['FILE_HASH']==b64encode(payload.digest()).decode()
 audit['payload_signed_by']=verify(signed.digest(),end_sig)
 audit['payload_sha256']=payload.hexdigest()
 audit['sha256']=hashlib.file_digest(path.open('rb'),'sha256').hexdigest()
 audit['md5']=hashlib.file_digest(path.open('rb'),'md5').hexdigest()
 assert audit['md5']==m['md5sum']
 ota_meta=dict(x.split('=',1) for x in z.read('META-INF/com/android/metadata').decode().splitlines() if '=' in x)
 audit['build']={k:v for k,v in ota_meta.items() if k in ('post-build','post-build-incremental','pre-device','post-security-patch-level','ota-type')}
 assert ota_meta['post-build-incremental']=='B.17372f8_f96398_f60da4'
 print(audit,flush=True)
audit['images']={}
for part in p.partitions:
 name=part.partition_name
 if name not in 'boot init_boot vendor_boot dtbo uefi xbl xbl_config vbmeta abl'.split():continue
 img=P('device/images')/(name+'_a.img');size=part.new_partition_info.size
 stock=part.new_partition_info.hash.hex();device=img.read_bytes()
 assert 0<size<=len(device)
 exact=hashlib.sha256(device[:size]).hexdigest()
 row=dict(signed_bytes=size,stock_sha256=stock,device_prefix_sha256=exact,match=stock==exact,padding_zero=not any(device[size:]))
 print(name,row['match'],row['padding_zero'],flush=True)
 if not early:
  out=io.BytesIO()
  for op in part.operations:
   assert op.type in (op.REPLACE,op.REPLACE_XZ,op.REPLACE_BZ,op.ZERO)
   assert op.type==op.ZERO or len(op.dst_extents)==1
   data_for_op(op,f,out,None,start,p.block_size)
  raw=out.getvalue()
  assert len(raw)==size and hashlib.sha256(raw).hexdigest()==stock
  orig=P('packages/ColorOS-C11-stock');orig.mkdir(exist_ok=True)
  (orig/(name+'.img')).write_bytes(raw)
  row['extracted']=True
 audit['images'][name]=row
assert len(audit['images'])==9
P('reports/'+('ota-metadata.json' if early else 'coloros.json')).write_text(json.dumps(audit,indent=2)+'\n')
