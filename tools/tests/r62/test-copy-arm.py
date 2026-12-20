#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Run the arm64e copy routine on synthetic pixels. Instruction counts are not timings."""
import argparse
import random
import runpy
import struct
from pathlib import Path
import unicorn as uc
import unicorn.arm64_const as arm

if not __debug__:
    raise SystemExit('requires assertions')
root=Path(__file__).resolve().parents[3]
symtab=runpy.run_path(str(root/'scripts/macho_methods.py'))['symtab']
code=0x100000
stack=0x200000
out=0x400000
inp=0x1800000
space=0x1000000

def load(path,old):
    data=path.read_bytes()
    syms,sections=symtab(data)
    nm='__ZN10plrdisplay10copyScaledENS_7SurfaceES0_'+('' if old else 'b')
    (i,entry),=[(i,x) for n,t,i,x in syms if n==nm and t&14==14]
    addr,size,filepos,rel,num=sections[i-1]
    raw=bytearray(data[filepos:filepos+size])
    end=min([v for n,t,z,v in syms if z==i and v>entry and (t&14)==14 and n.startswith('_')]+[addr+size])
    # Resolve the one local call to valid() just as a static link does.
    # Never emulate external code or patch the compiled copy loop.
    for j in range(num):
        place,flags=struct.unpack_from('<II',data,rel+8*j)
        if not entry<=place+addr<end: continue
        assert flags>>28==2 and (flags>>24)&15==13
        name,_,sec,target=syms[flags&0xffffff]
        assert name=='__ZN10plrdisplay5validERKNS_7SurfaceEjj' and sec==i
        disp=target-(addr+place)
        assert not disp%4 and abs(disp)<1<<27 and struct.unpack_from('<I',raw,place)==(0x94000000,)
        struct.pack_into('<I',raw,place,0x94000000|((disp//4)&0x3ffffff))
    return bytes(raw),entry-addr

def execute(obj,width,height,offset,enabled,old=False,measure=False):
    srcpitch=(width*4+127)&~127
    dstpitch=width*4+(16 if height<1024 else 0)
    n=srcpitch*height
    m=dstpitch*height
    assert max(m,n)+256<space
    rng=random.Random(width+height+offset)
    pixels=rng.randbytes(n)
    want=bytearray(b'X'*(m+256))
    for y in range(height):
        s=y*srcpitch
        d=128+offset+y*dstpitch
        want[d:d+width*4]=pixels[s:s+width*4]
        want[d+3:d+width*4:4]=b'\xff'*width
    machine=uc.Uc(uc.UC_ARCH_ARM64,uc.UC_MODE_ARM)
    machine.ctl_set_cpu_model(arm.UC_CPU_ARM64_MAX)
    text,entry=obj
    assert len(text)<0x7e000
    machine.mem_map(code,0x80000)
    machine.mem_write(code,text)
    machine.mem_protect(code,0x80000,uc.UC_PROT_READ|uc.UC_PROT_EXEC)
    machine.mem_map(stack,0x10000)
    machine.mem_map(inp,space)
    machine.mem_write(inp+128,pixels)
    machine.mem_protect(inp,space,uc.UC_PROT_READ)
    machine.mem_map(out,space)
    machine.mem_write(out,b'X'*len(want))
    for pos,base,size,pitch in ((0,out+128+offset,m,dstpitch),(64,inp+128,n,srcpitch)):
        machine.mem_write(stack+pos,struct.pack('<QQQII',base,size,pitch,width,height))
    stop=code+0x7f000
    for reg,val in ((arm.UC_ARM64_REG_X0,stack),(arm.UC_ARM64_REG_X1,stack+64),
                    (arm.UC_ARM64_REG_X2,int(enabled)),(arm.UC_ARM64_REG_SP,stack+0x8000),
                    (arm.UC_ARM64_REG_LR,stop)):
        machine.reg_write(reg,val)
    count=[0]
    if measure:
        def visit(_,pc,size,context):
            count[0]+=size//4
        machine.hook_add(uc.UC_HOOK_BLOCK,visit)
    machine.emu_start(code+entry,stop,timeout=10000000)
    assert machine.reg_read(arm.UC_ARM64_REG_PC)==stop
    if not old:
        assert machine.reg_read(arm.UC_ARM64_REG_X0)==int(enabled and not offset)
    assert machine.mem_read(out,len(want))==want,(width,height,offset,enabled)
    return count[0]

def main():
    cli=argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--object',type=Path,default=root/'port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree/build/plr-touch/PlrA829.o')
    cli.add_argument('--baseline',type=Path,help='optional R61 PlrA829.o')
    args=cli.parse_args()
    current=load(args.object,False)
    old=load(args.baseline,True) if args.baseline else None
    for w,h in ((1272,2800),(1080,2378)):
        for off in (0,4,8,12):
            execute(current,w,7,off,True)
        execute(current,w,7,0,False)
        after=execute(current,w,h,0,True,measure=True)
        before=execute(old or current,w,h,0,False,old=bool(old),measure=True)
        assert 0<after<before
        print('PASS arm64e',w,h,'BGRA, opaque, padding, fallback. Instructions',
              'R61' if old else 'scalar',before,'paired',after,'%.2f%% reduction'%(100*(1-after/before)))

if __name__=='__main__':
    main()
