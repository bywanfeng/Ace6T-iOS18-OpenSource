"""arm64e signed vtable metadata from local relocatable kernel objects."""
import struct
def get(format,blob,offset): return struct.unpack_from('<'+format,blob,offset)
def symtab(data):
 magic,arch,cpu,kind,n,total=get('6I',data,0)
 assert (magic,arch,cpu&255,kind)==(0xfeedfacf,0x100000c,2,1)
 sections=[];at=32
 for i in range(n):
  cmd,sz=get('II',data,at)
  if cmd==0x19:
   for k in range(get('I',data,at+64)[0]):
    sec=at+72+80*k
    name,seg,addr,size,off,align,rel,num=get('16s16sQQ4I',data,sec)
    sections.append((addr,size,off,rel,num))
  if cmd==0x2: so,count,st,_=get('4I',data,at+8)
  if cmd==0x32: assert get('II',data,at+8)==(2,0x120600)
  at+=sz
 assert at==32+total
 syms=[]
 for i in range(count):
  idx,typ,sec,desc,value=get('IBBHQ',data,so+i*16)
  syms.append((data[st+idx:data.index(b'\0',st+idx)].decode(),typ,sec,value))
 return syms,sections
def dispatch(path,table):
 data=path.read_bytes()
 symbols,sections=symtab(data)
 [(ix,base)]=[(i,v) for n,t,i,v in symbols if n==table and t&14==14]
 addr,size,off,rel,num=sections[ix-1]
 assert addr<=base<addr+size and data[off+base-addr:off+base-addr+16]==bytes(16)
 methods={}
 for i in range(num):
  at,flags=get('II',data,rel+i*8)
  if flags>>28!=11:continue
  assert flags>>24&15==14
  word=get('Q',data,off+at)[0]
  assert word>>63 and word&0xffffffff==0
  methods[addr+at]=(symbols[flags&0xffffff][0],(1,(word>>49)&3,(word>>32)&65535,(word>>48)&1))
 slots=[];pos=base+16
 while pos in methods:
  slots.append(methods[pos]);pos+=8
 return slots
