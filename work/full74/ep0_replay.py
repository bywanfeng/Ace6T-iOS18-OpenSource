"""Compare only the modified portions of the two PLR110 bringups offline.
No device I/O. The DWC3 status and DMA pages are fixtures, not hardware evidence.
Run with ../venv/bin/python -B ep0_replay.py.
"""
from pathlib import Path
import hashlib,json,struct,sys
import unicorn as u
from unicorn import arm64_const as cpu

BASE=Path(__file__).resolve().parent
sys.path.insert(0,str(BASE.parent/'mu-panel/provider'))
import audit
PREV=BASE/'out/b98ffe80d6976d3f'
def firmware(previous):
    doc=json.loads(((PREV if previous else BASE)/'c11-provenance.json').read_text())
    driver=doc['drivers']['UsbfnDwc3Dxe']
    if previous:
        with (PREV/'boot.img').open('rb') as f:
            f.seek(4096+0x400000)
            fd=f.read(0x300000)
        volume=audit.volumes(fd,1)[0]
    else:
        volume=(BASE/'uefi/mu/Build/macanPkg/DEBUG_CLANGPDB/FV/FVMAIN.Fv').read_bytes()
    pe,=[s[16] for guid,name,s in audit.files(volume) if guid==driver['guid']]
    assert hashlib.sha256(pe).hexdigest()==driver['io_trace']['image_sha256']
    return pe

def replay(previous,timeout=False,reply=0x010106):
    pe=firmware(previous)
    m=u.Uc(u.UC_ARCH_ARM64,u.UC_MODE_ARM)
    base,q,fb,stack=0xc0780000,0xa8110000,0xfc800000,0x200000
    state=q-0x10000
    p=q+14392+131072
    dwc,ctl,sts,trb=0xa600000,0xa60c704,0xa60c70c,0xc05ed000
    context,request,mapping,shim=0x305000,0x306000,0x308000,0x302000
    for a,size in [(base,len(pe)),(state,0x40000),(stack-0x10000,0x10000),(fb,0xe00000),
                   (dwc+0xc000,4096),(trb,4096),(0x300000,0x10000)]:
        m.mem_map(a,size)
    m.mem_write(base,pe)
    def store(a,v):m.mem_write(a,struct.pack('<Q',v))
    def word(a):return struct.unpack('<Q',m.mem_read(a,8))[0]
    def set32(a,v):m.mem_write(a,struct.pack('<I',v))
    def field(i):return word(p+i*8)
    for i,n in [(42,31),(59,42),(116,fb),(117,0x2b00000),(118,3)]:store(state+8*i,n)
    store(q,0x3247424438344c50);store(q+8,42)
    for i,n in [(0,int(not timeout)),(8,base),(14,3),(18,trb),(20,2),(41,int(not timeout))]:store(p+i*8,n)
    if not previous:store(p+63*8,1)
    store(context+0x1e0,dwc);store(context,dwc)
    store(base+0x16500,0x300000);store(0x300000+0xf8,shim)
    assert word(base+0x161b0)==0x6e3c
    store(base+0x161b0,base+0x6e3c)
    m.mem_write(shim,bytes.fromhex('c0035fd6c0035fd6'))
    # Seed the state seen at +3EEC: empty EP0 pending list, one free
    # transfer, descriptor ring and setup buffer. Let C.11 build the TRB.
    def link(a,b):store(a,b);store(a+8,b)
    link(context+0x7b8,context+0x7b8)
    link(context+0x9b8,request);link(request,context+0x9b8)
    set32(context+0x9c8,1);store(request+0x450,0x307000)
    store(context+0xdd0,0xc0a0a000)
    c=context+0x1f0
    store(c,dwc);set32(c+0x18,1);store(c+0x20,mapping);set32(c+0x30,64)
    for off in (0,8,0x10,0x20,0x28):store(mapping+off,trb)
    set32(mapping+0x18,4096)
    for a,v in [(ctl,0x10f00000),(sts,0xd20001),(dwc+0xc200,0x102400),(dwc+0xc80c,0x10002)]:set32(a,v)
    access=[];pixels=[0];stalls=[0]
    def io(vm,kind,addr,size,val,data):
        access.append([hex(addr-dwc),hex(val) if kind==u.UC_MEM_WRITE else 'R'])
        if not previous and addr==dwc+0xc80c and kind==u.UC_MEM_WRITE:
            assert field(39)==1 and field(37)==0x1c80c00000506
    def pixel(vm,kind,addr,size,val,data):
        assert addr+size<=fb+1272*2800*4
        pixels[0]+=size//4
    def callback(vm,pc,size,data):
        if pc==shim:
            stalls[0]+=1
            if not timeout:
                if stalls[0]==1:set32(sts,0x20001)
                else:set32(dwc+0xc80c,reply)
            return
    m.hook_add(u.UC_HOOK_MEM_READ|u.UC_HOOK_MEM_WRITE,io,None,dwc+0xc000,dwc+0xcfff)
    m.hook_add(u.UC_HOOK_MEM_WRITE,pixel,None,fb,fb+0xdfffff)
    m.hook_add(u.UC_HOOK_CODE,callback,None,shim,shim+4)
    m.reg_write(cpu.UC_ARM64_REG_X0,context);m.reg_write(cpu.UC_ARM64_REG_X19,context)
    m.reg_write(cpu.UC_ARM64_REG_X18,0x4212);m.reg_write(cpu.UC_ARM64_REG_SP,stack)
    try:m.emu_start(base+0x3eec,base+0x3ef0,count=21000000)
    except u.UcError as err:raise RuntimeError(hex(m.reg_read(cpu.UC_ARM64_REG_PC)-base),access[-5:]) from err
    assert m.reg_read(cpu.UC_ARM64_REG_PC)==base+0x3ef0 and m.reg_read(cpu.UC_ARM64_REG_SP)==stack
    assert m.reg_read(cpu.UC_ARM64_REG_X18)==0x4212 and m.reg_read(cpu.UC_ARM64_REG_X19)==context
    rc=m.reg_read(cpu.UC_ARM64_REG_X0)
    if timeout:
        assert rc==0x8000000000000012 and field(34)==rc and stalls[0]==10001
        assert [e for e in access if e[1]!='R']==[['0xc704','0x90f00000'],['0xc704','0x10f00000']]
        return dict(timeout=True,run_withdrawn=True,stall_calls=stalls[0])
    assert rc==0 and field(33)==0x90f0000000020001 and field(35)==word(trb) and field(36)==word(trb+8)
    assert [item for item in access if item[1]!='R'][-4:]==[['0xc800','0x0'],['0xc804',hex(trb)],['0xc808','0x0'],['0xc80c','0x506']],access
    if not previous:
        assert field(39)==3 and field(37)==0x2c80c00000000|reply and field(38)==len(access)
        assert field(51)==(2<<32)|reply
        assert pixels[0]==4*12*5
        assert field(54)==4
        for i,col in enumerate((13,16,7,3)):
            a=fb+4*((1294+9*i)*1272+126+col*60)
            assert struct.unpack('<I',m.mem_read(a,4))[0]==0xff82ee94
    result=dict(sha256=audit.sha(pe),io=access.copy(),pixel_writes=pixels[0],trb_control=hex(word(trb+8)),
                stall_calls=stalls[0],ep0_callback_outer_return=rc,cmd_reply=hex(reply))
    if previous or reply&0xf000:return result
    # Continue at the tested C.11 call sites, using known queue heads and
    # a synthetic SET_ADDRESS(42) packet. No descriptor or bus is simulated.
    def run(start,stop,regs):
        for reg,value in regs.items():m.reg_write(getattr(cpu,'UC_ARM64_REG_X'+str(reg)),value)
        m.emu_start(base+start,base+stop,count=200000)
        assert m.reg_read(cpu.UC_ARM64_REG_PC)==base+stop and m.reg_read(cpu.UC_ARM64_REG_SP)==stack
    free=context+0x1c8;notices=context+0x1b8;entry=0x304000
    link(free,entry);link(entry,free);link(notices,notices)
    run(0x3ef0,0x3f04,{19:context})
    assert word(notices)==entry and word(free)==free and word(entry+16)&0xffffffff==5
    # The upper driver drains BusEventAttach before dispatching SETUP.
    # Recycle the fixture's single queue entry for EfiUsbMsgSetupPacket.
    link(notices,notices);link(free,entry);link(entry,free)
    for evt in (0x060101c0,0x101,0x201,0x40):
        set32(0x30a000,evt)
        run(0xa368,0xa374,{10:0x30a000,9:0x30a018,19:0x30a010})
        assert word(0x30a010)==field(53)==evt
        run(0xbed8,0x4200,{0:dwc+0xc40c,1:4,30:base+0x4200})
    setup=0xc0a0a000
    m.mem_map(setup,4096);store(setup,0x002a0500)
    set32(dwc+0xc700,0x800004)
    run(0x70a4,0x70a8,{0:context,1:setup,2:0x30b000,3:0x30b008})
    assert word(dwc+0xc700)&0xffffffff==0x800004|(42<<3)
    import usbjournal
    events=[usbjournal.decode(field(65+i*3),field(66+i*3)) for i in range(field(54))]
    assert [r['kind'] for r in events]==['run','running','ep_command','ep0_result','queue_enter',
        'queue_return','event_ack','event_ack','event_ack','event_ack','setup','dcfg']
    assert events[-2]['bRequest']==5 and events[-2]['wValue']==events[-1]['address']==42
    result.update(synthetic_events=events)
    return result
if __name__=='__main__':
    prior=replay(True)
    changed=replay(False)
    assert changed['io']==prior['io']
    fault=replay(False,reply=0x011106)
    print(json.dumps(dict(source='AArch64 C.11 call-site replay, including queue, event copy and SET_ADDRESS. Synthetic DMA, event words, control packet and controller replies. No physical hardware.',
          previous=prior,candidate=changed,timeout=replay(False,True),
          fault={k:fault[k] for k in ('ep0_callback_outer_return','cmd_reply')}),indent=2))
