"""Replay the *submitted* firmware to locate the last visible DXE init step.
No USB, hardware, flash or storage bus. Stop at unmodelled accesses.
"""
import sys,struct,json,time,re,uuid
from pathlib import Path
import unicorn as u
from unicorn import arm64_const as a
from selected import OUT,NONCE,INFO,IMAGE,SHA,sha,BASE as D
sys.path.insert(0,str(D.parent/'mu-exec'))
import trace as support
from trace import cells,symbols,x,pc,getreg,BASE,END,FD,HEAP,TOP
import pefile
B=D/'uefi/mu/Build/macanPkg/DEBUG_CLANGPDB'
def run():
    raw=IMAGE.read_bytes()
    assert sha(raw)==SHA and raw[:8]==b'ANDROID!'
    k=raw[4096:4096+struct.unpack_from('<I',raw,8)[0]]
    assert sha(k)==INFO['kernel_sha256'] and k[0x400000:0x700000]==(B/'FV/SILICIUM_UEFI.fd').read_bytes()
    dt=0xb67da000
    tree=(D.parent/'mu-high74/inputs/live.dtb').read_bytes()
    initrd=[int.from_bytes(tree[p:p+n],'big') for p,n in cells(tree)]
    stock=BASE+INFO['stock_offset']
    assert BASE+len(k)<dt and dt+len(tree)<initrd[0]<initrd[1]<=END
    m=u.Uc(u.UC_ARCH_ARM64,u.UC_MODE_ARM)
    for cp,flags in [((1,1,3,6,0),(1<<10)|1),((1,1,3,4,0),1<<31)]:
        m.reg_write(a.UC_ARM64_REG_CP_REG,(*cp,getreg(m,cp)|flags))
    rw=u.UC_PROT_READ|u.UC_PROT_WRITE
    for loc,n,p in [(BASE,END-BASE,u.UC_PROT_READ),(FD,0x300000,u.UC_PROT_ALL),(HEAP,TOP-HEAP,u.UC_PROT_ALL),
             (0xa7600000,0x4d000,rw),(0xfc800000,0x2b00000,rw)]:
        m.mem_map(loc,n,p)
    m.mem_protect(BASE,0x80000,u.UC_PROT_READ|u.UC_PROT_EXEC)
    m.mem_protect(BASE+0x80000,0x380000,rw)
    m.mem_protect(stock,4096,u.UC_PROT_READ|u.UC_PROT_EXEC)
    # Empty synthetic SMEM only. Never infer register contents on the PLR110.
    for loc,n in [(0x1f00000,0x100000),(0x81d00000,0x200000),(0x14680000,0x1000)]:
        m.mem_map(loc,n,rw)
    m.mem_write(BASE,k)
    m.mem_write(dt,tree)
    m.mem_protect(initrd[0],(initrd[1]-initrd[0]+4095)&~4095,u.UC_PROT_NONE)
    m.reg_write(a.UC_ARM64_REG_X0,dt)
    m.reg_write(a.UC_ARM64_REG_SP,0x181000)
    emulate={}
    support.attach_gic(m,['v3','gic'],dict(cntfrq_model=19200000),lambda *args,**kw:None,dispatch=emulate)
    t=time.monotonic_ns()
    last=[]
    def model(vm,reg,cp,arg):
        if cp[:5] in [(14,0,3,3,1),(14,0,3,3,2)]:
            vm.reg_write(reg,(time.monotonic_ns()-t)*192//10000)
            vm.reg_write(a.UC_ARM64_REG_PC,pc(vm)+4)
            return 1
        return emulate['MRS'](vm,reg,cp,arg)
    def intr(vm,no,arg):
        addr=pc(vm)
        inst=int.from_bytes(vm.mem_read(addr,4),'little')
        prev=int.from_bytes(vm.mem_read(addr-4,4),'little')
        if 0xd4000003 in (inst,prev):
            # No secure service is available in the emulator.
            if x(vm,0) not in (0x84000009,0x84000008):
                if len(last)<30:print('unavailable SMC',hex(x(vm,0)),hex(addr),flush=True)
                last.append(x(vm,0))
                if len(last)<500:
                    vm.reg_write(a.UC_ARM64_REG_X0,(1<<64)-1)
                    if inst==0xd4000003:vm.reg_write(a.UC_ARM64_REG_PC,addr+4)
                    return
        print('trap',no,hex(addr),hex(x(vm,30)),hex(x(vm,0)),flush=True)
        vm.emu_stop()
    def invalid(vm,kind,addr,n,value,arg):
        print('memory stop',kind,hex(addr),hex(pc(vm)),hex(x(vm,30)),flush=True)
        return False
    logdir=OUT/'host-replay'
    logdir.mkdir(exist_ok=True)
    names=json.loads((OUT/'guids.json').read_text()) if (OUT/'guids.json').exists() else {}
    def entry(vm,kind,addr,n,v,data):
        print('DXE',names.get(f'{v:08x}',hex(v)),flush=True)
    m.hook_add(u.UC_HOOK_INSN,model,None,1,0,a.UC_ARM64_INS_MRS)
    m.hook_add(u.UC_HOOK_INSN,emulate['MSR'],None,1,0,a.UC_ARM64_INS_MSR)
    m.hook_add(u.UC_HOOK_MEM_INVALID,invalid)
    m.hook_add(u.UC_HOOK_INTR,intr)
    q=0xa8110000
    m.hook_add(u.UC_HOOK_MEM_WRITE,entry,None,q+40,q+47)
    try:m.emu_start(BASE,stock,timeout=45000000)
    except u.UcError as err:print('model stopped',err)
    magic,nonce,cnt,num=struct.unpack('<4Q',m.mem_read(q,32))
    print('simulated',NONCE,'pc',hex(pc(m)),hex(x(m,30)),'events',cnt,'bytes',num,flush=True)
    assert magic==0x3247424438344c50 and nonce==int(NONCE,16)
    events=[]
    for i in range(min(cnt,256)):
        tick,g,code,st,at,esr,far=struct.unpack('<7Q',m.mem_read(q+56*(i+1),56))
        events.append([names.get(f'{g:08x}',hex(g)),hex(code),hex(st),hex(at),hex(esr),hex(far)])
    print(events[-5:])
    data=bytes(m.mem_read(q+14392,131072))
    data=data[:num] if num<=len(data) else data[num%len(data):]+data[:num%len(data)]
    (logdir/'serial.txt').write_bytes(data)
    (logdir/'events.json').write_text(json.dumps(dict(hardware=False,events=events),indent=2))
    print(data[-620:].decode(errors='replace'))
if __name__=='__main__':run()
