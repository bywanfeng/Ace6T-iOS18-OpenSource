"""Replay the actual built PlrBds trace sender into serve.listen.
Only one tiny volume fixture. No ADB, USB, image submission or boot.
"""
import contextlib,hashlib,json,re,struct,tempfile
from pathlib import Path
from unittest.mock import patch
import pefile
from unicorn import Uc,UC_ARCH_ARM64,UC_MODE_ARM,UC_HOOK_CODE
from unicorn.arm64_const import UC_ARM64_REG_X0 as X, UC_ARM64_REG_LR as LR, UC_ARM64_REG_SP as SP, UC_ARM64_REG_PC as PC
import serve

D=Path(__file__).resolve().parent
B=D/'uefi/mu/Build/macanPkg/DEBUG_CLANGPDB/AARCH64'
def replay():
    pe=pefile.PE(str(B/'PlrBds.efi'))
    link=(B/'macanPkg/PlrBds/OUTPUT/PlrBds.map').read_text()
    def sym(s):return int(re.search(r'(?m)^([a-f0-9]+) 0+\s+0\s+'+s+r'$',link)[1],16)
    m=Uc(UC_ARCH_ARM64,UC_MODE_ARM)
    m.mem_map(0,pe.OPTIONAL_HEADER.SizeOfImage)
    m.mem_write(0,pe.get_memory_mapped_image())
    state,q,stack,ret,buf=0xa8100000,0xa8110000,0x200000,0x1e0000,0x1e1000
    m.mem_map(state,0x40000)
    m.mem_map(ret,stack-ret)
    nonce=0xdeadbeef11223344
    serial=(b'x'*63+b'\n')*640
    def put(a,*values):m.mem_write(a,struct.pack('<%dQ'%len(values),*values))
    put(state+8*59,nonce);put(q,0x3247424438344c50,nonce,1,len(serial))
    put(q+56,1234,0x94f8a6a7,0x26,0,0,0,0)
    m.mem_write(q+14392,serial)
    log=q+14392+131072
    put(log+54*8,3)
    put(log+64*8,110,1,1<<32,120,5,0x002a0500,130,6,42<<3)
    m.mem_write(sym('StreamReady'),b'\1')
    frames=[]
    def transfer(cpu,pc,n,data):
        ep,p,size=[cpu.reg_read(X+i) for i in (1,2,3)]
        if ep==129:
            assert size==64
            frames.append(bytes(cpu.mem_read(p,size)))
        else:assert ep==1 and size==len(block)
        cpu.reg_write(X,1);cpu.reg_write(PC,cpu.reg_read(LR))
    m.hook_add(UC_HOOK_CODE,transfer,None,sym('transfer'),sym('transfer'))
    def call(name,n=0):
        m.reg_write(SP,stack);m.reg_write(LR,ret)
        for i,v in enumerate([sym('cable'),buf,n]):m.reg_write(X+i,v)
        m.emu_start(sym(name),ret,count=5000000)
        assert m.reg_read(PC)==ret and m.reg_read(X)==1
    def stage(i,a=0,b=0):frames.append(struct.pack('<8s7Q',b'PLR18LOG',nonce,i,0,a,b,0,0))
    stage(1)
    call('FlushDebug')
    for i in [0x11,2,3,4]:stage(i)
    stage(0x41,0x8c0000000,1<<32);stage(5,(1<<40)-1,(1<<40)-1)
    block=b'PLR110 test segment'
    sha=hashlib.sha256(block).digest()
    frames.append(serve.HEAD.pack(b'PLR18USB',0,len(block),0,len(block),sha))
    call('ReceiveWithDebug',len(block));call('FlushDebug')
    frames.append(serve.HEAD.pack(b'PLR18END',38,8262,len(block),0,bytes(32)))
    lifecycle=[]
    class Device:
        def getBusNumber(self):return 20
        def getPortNumber(self):return 4
        def getDeviceSpeed(self):return 3
        def getConfiguration(self):return 1
        def claimInterface(self,i):
            assert i==0
            lifecycle.append('claim')
            return serve.usb1._ReleaseInterface(self,i)
        def releaseInterface(self,i):
            assert i==0
            lifecycle.append('release')
        def open(self):
            lifecycle.append('open')
            return self
        def close(self):lifecycle.append('close')
        def bulkRead(self,ep,n,timeout):
            assert (ep,n)==(129,64)
            return frames.pop(0)
        def bulkWrite(self,ep,data,timeout):
            assert ep==1 and data==block
            return len(data)
        def getDeviceList(self,skip_on_error):return []
    with tempfile.TemporaryDirectory(dir=D/'tmp') as tmp:
        dest=Path(tmp)
        path=dest/'media/PLR110/V00.BIN'
        path.parent.mkdir(parents=True)
        path.write_bytes(block);path.chmod(0o400)
        notes={}
        def fake_serve(take,write,rows):
            req=take()
            assert req==serve.HEAD.pack(b'PLR18USB',0,len(block),0,len(block),sha)
            assert write(path.read_bytes())==len(block)
            assert take()[:8]==b'PLR18END'
            return dict(fixture=True)
        with patch.object(serve.usb1,'USBContext',lambda:contextlib.nullcontext(Device())), \
             patch.multiple(serve,OUT=dest,ROUND=dest,NONCE=f'{nonce:016x}',select=lambda ctx:ctx,serve=fake_serve):
            serve.listen([],lambda k,v:notes.update({k:v}),lambda:False)
        assert lifecycle==['open','claim','release','close']
        assert not frames and (dest/'firmware.log').read_bytes()==serial
        entries=[json.loads(line) for line in (dest/'usb-transfer.jsonl').read_text().splitlines()]
        closed=entries[-1]
        assert closed['error'] is None and closed['sent']==closed['device_bytes']==len(block)
        assert closed['requests']==closed['device_blocks']==1 and closed['device_events']==3
        assert [x['address'] for x in entries if x.get('kind')=='dcfg']==[42]
        assert not any('PLR110 test segment' in str(x) for x in entries)
        return dict(scope='host only, actual PlrBds trace code, simulated transfer and one short block',
                    usb_device=False,serial_bytes=len(serial),serial_exact=True,
                    trace=notes['trace_received'],device_events=closed['device_events'],
                    example_setup_address=42,request_count=closed['requests'],
                    sent=closed['sent'],received=closed['device_bytes'])
if __name__=='__main__':print(json.dumps(replay(),indent=2))
