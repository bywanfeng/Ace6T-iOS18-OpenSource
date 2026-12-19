"""Exercise actual AArch64 PE code with a small, allow-listed EFI service table."""
import struct, json, hashlib, os
from pathlib import Path
import pefile
from unicorn import Uc,UC_ARCH_ARM64,UC_MODE_ARM,UC_HOOK_CODE,UC_PROT_READ,UC_PROT_WRITE,UC_PROT_EXEC
from unicorn.arm64_const import UC_ARM64_REG_SP as SP,UC_ARM64_REG_LR as LR,UC_ARM64_REG_X0 as X0
os.chdir(Path(__file__).resolve().parents[1])
image=Path("builds/diagnostic.efi").read_bytes()
pe=pefile.PE(data=image)
assert pe.FILE_HEADER.Machine==0xaa64 and pe.OPTIONAL_HEADER.Subsystem==10
assert not hasattr(pe,'DIRECTORY_ENTRY_IMPORT') and not hasattr(pe,'DIRECTORY_ENTRY_DELAY_IMPORT')
def run(case):
 u=Uc(UC_ARCH_ARM64,UC_MODE_ARM);base=0x20000000;st=0x100000;bs=st+4096;out=bs+4096;inp=out+4096;gop=inp+4096;mode=gop+64;info=mode+64
 gate=0x300000;ret=gate+0x100;stack=0x400000
 for at,size in [(base,pe.OPTIONAL_HEADER.SizeOfImage),(st,0x5000),(gate,0x1000),(stack,0x10000)]:u.mem_map(at,size,UC_PROT_READ|UC_PROT_WRITE)
 u.mem_write(base,pe.get_memory_mapped_image())
 for s in pe.sections:
  prot=UC_PROT_READ
  if s.Characteristics&0x80000000:prot|=UC_PROT_WRITE
  if s.Characteristics&0x20000000:prot|=UC_PROT_EXEC
  assert prot!=7
  u.mem_protect(base+s.VirtualAddress,(s.Misc_VirtualSize+4095)&~4095,prot)
 u.mem_write(gate,b'\xc0\x03\x5f\xd6'*64)
 u.mem_protect(gate,0x1000,UC_PROT_READ|UC_PROT_EXEC)
 def put(a,v):u.mem_write(a,struct.pack('<Q',v))
 def get(a):return struct.unpack('<Q',u.mem_read(a,8))[0]
 put(st,0x5453595320494249 if case!='bad_signature' else 0)
 put(st+48,inp if case!='no_keyboard' else 0);put(st+64,out if case!='no_console' else 0);put(st+96,bs)
 put(out+8,gate);put(inp+8,gate+4);put(bs+56,gate+8);put(bs+248,gate+12);put(bs+320,gate+16)
 put(gop+24,mode);put(mode+8,info);put(mode+16,36)
 u.mem_write(info,struct.pack('<9I',0,1272,2800,1,0,0,0,0,1280))
 u.mem_protect(st,0x5000,UC_PROT_READ)
 lines=[];calls=[0]*5
 def hook(uc,pc,size,unused):
  i=(pc-gate)//4;calls[i]+=1
  a,b,c,d,e=[uc.reg_read(X0+j) for j in range(5)]
  result=0
  if i==0:
   assert a==out
   msg=bytes(u.mem_read(b,192)).decode('utf-16-le',errors='replace').split('\0')[0]
   lines.append(msg)
  elif i==1:
   assert a==inp
   if case=='timeout':result=0x8000000000000006
   elif case=='key_failure':result=0x8000000000000007
   elif case=='escape':putkey=(23,0)
   elif calls[i]==1:putkey=(2,0)
   else:putkey=(0,13)
   if not result:u.mem_write(b,struct.pack('<HH',*putkey))
  elif i==2:
   if case=='short_buffer':result=0x8000000000000005
   ds=[(7,0x880000000,0x40000,0),(7,0x8c0000000,0x140000,0),(0,0xa00000000,0x200000,0),
       (7,0x8c0000000,0x280000,1<<63),(7,0x900000000,(1<<64)-1,0)]
   blob=b''.join(struct.pack('<IIQQQQQ',k,0,p,0,n,attr,0) for k,p,n,attr in ds)
   assert get(a)>=len(blob);u.mem_write(b,blob)
   put(a,0x100000 if case=='oversized' else len(blob)); put(c,77);put(d,0 if case=='bad_stride' else 48)
   u.mem_write(e,struct.pack('<I',1))
  elif i==3:assert a==50000
  elif i==4:
   assert bytes(u.mem_read(a,16)).hex()=='dea94290dc23384a96fb7aded080516a'
   if case=='no_gop':result=0x800000000000000e
   else:put(c,gop)
  uc.reg_write(X0,result)
 u.hook_add(UC_HOOK_CODE,hook,begin=gate,end=gate+19)
 u.reg_write(SP,stack+0xf000);u.reg_write(LR,ret);u.reg_write(X0,1);u.reg_write(X0+1,st)
 u.emu_start(base+pe.OPTIONAL_HEADER.AddressOfEntryPoint,ret,count=2000000,timeout=3000000)
 from unicorn.arm64_const import UC_ARM64_REG_PC
 assert u.reg_read(UC_ARM64_REG_PC)==ret
 log=''.join(lines)
 if case in ('no_console','bad_signature'):assert not log and u.reg_read(X0)==0x8000000000000002
 else:
  assert u.reg_read(X0)==0
  assert ('GOP unavailable' if case=='no_gop' else '1272x2800 stride 1280') in log
  assert ('Memory map unavailable' if case in ('short_buffer','bad_stride','oversized') else '5120 MiB') in log
  if case=='refresh':assert calls==[calls[0],2,2,1,2]
  if case=='timeout':assert calls[3]==300
  if case=='escape':assert calls[1]==1 and calls[3]==0
 return {'case':case,'calls':dict(zip(['output','key','map','stall','gop'],calls)),'console':log}
cases=[run(c) for c in ('refresh','escape','timeout','no_gop','no_keyboard','no_console','bad_signature','short_buffer','bad_stride','oversized','key_failure')]
Path('builds/diagnostic-tests.json').write_text(json.dumps({'sha256':hashlib.sha256(image).hexdigest(),'environment':'Unicorn AArch64, synthetic EFI callbacks only','cases':cases},indent=2))
print('PASS',len(cases),'AArch64 synthetic EFI cases',cases[0]['console'])
