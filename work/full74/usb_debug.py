"""PLR110 C.11 high-speed EP0 startup and IoLib trace for the RAM FV.

The measured port has four empty IoLib filters. Link PlrUsbIo into that
driver's existing .text extent in the debug FV. Reuse its IoLib, poll and
EP0 routines. Keep PE relocations and every protocol entry intact.
"""
import hashlib,re,struct,subprocess as sp,tempfile
from pathlib import Path

D=Path(__file__).resolve().parent
NDK=Path.home()/'Library/Android/sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/darwin-x86_64/bin'
PIN='d4004fd58d77707dc5d665f0cfb508cd7ac6e74b04dd2dd5b0da42a4f0fa9fe0'
def sha(b):return hashlib.sha256(b).hexdigest()

def build(stock):
    if sha(stock)!=PIN or len(stock)!=0x18000:raise ValueError('unexpected C.11 USB driver')
    if stock[0xf350:0xf368].hex()!='20008052c0035fd6c0035fd620008052c0035fd6c0035fd6':
        raise ValueError('IoLib filters have side effects')
    base=0x15940
    if any(stock[base:0x16000]):raise ValueError('no debug text space')
    with tempfile.TemporaryDirectory(dir=D/'tmp') as tmp:
        t=Path(tmp)
        (t/'io.ld').write_text('''
          C11Read = 0xbe64;
          C11Write = 0xbed8;
          C11Wait = 0xa7ec;
          C11Ep0 = 0x6a6c;
          C11Attach = 0x210c;
          C11Setup = 0x64d4;
          C11Continue = 0xa374;
          SECTIONS { . = 0x15940; .text : { *(.text.entry) *(.text*) *(.rodata*) } }
        ''')
        def run(*cmd):sp.run(cmd,cwd=t,check=True)
        run(NDK/'clang','--target=aarch64-none-elf','-Oz','-ffreestanding','-fpie',
            '-fno-stack-protector','-fno-builtin','-mgeneral-regs-only','-ffixed-x18',
            '-mstrict-align','-fno-asynchronous-unwind-tables','-Wall','-Werror',
            '-I',t,'-c',D/'PlrUsbIo.c','-o','io.o')
        run(NDK/'ld.lld','-T','io.ld','--no-undefined','-e','PlrUsbIo','-o','io.elf','io.o')
        run(NDK/'llvm-objcopy','-O','binary','--only-section=.text','io.elf','io.bin')
        code=(t/'io.bin').read_bytes()
        symbols=sp.check_output([NDK/'llvm-nm','-n','io.elf'],cwd=t,text=True)
        if not re.search(r'(?m)^0*15940 T PlrUsbIo$',symbols) or not 1<=len(code)<=0x16000-base:
            raise ValueError(('invalid IoLib trace layout',symbols,len(code)))
    debug=bytearray(stock)
    debug[base:base+len(code)]=code
    rva_run=int(re.search(r'(?m)^([a-f0-9]+) T PlrRunEp0$',symbols)[1],16)
    if not base<rva_run<base+len(code) or rva_run%4:raise ValueError('bad EP0 entry')
    def branch(pos,name,link=True):
        rva=int(re.search(r'(?m)^([a-f0-9]+) T '+name+'$',symbols)[1],16)
        if not base<rva<base+len(code) or rva%4:raise ValueError(name)
        return (0x94000000 if link else 0x14000000)|((rva-pos)//4)
    if stock[0xa368:0xa378].hex()!= '4b0140b9ea0309aa6b0200b90c0140f9':
        raise ValueError('C.11 event load or X12 liveness changed')
    # 0114-mh2lm-usb-arm-after-run.patch, adapted to the C.11 USB2 path.
    # Keep both the hardware and ring context's initial EP0 max packet at
    # 64 bytes. Move the one RUN write from after init to before EP0 arm.
    # 61e8 is the original function's common frame restore and return.
    edits={
        # PLR110 live.dts dwc3@a600000: disable-clk-gating and
        # usb2-gadget-lpm-disable. Preserve the original power scale and
        # readback. x21=GCTL, so DCFG = GCTL + 0x5f0 saves one instruction.
        0x3be8:(0xaa1503e0,0x32000021), # orr w1,w1,#1
        0x3bec:(0x940020bb,0xaa1503e0), # mov x0,x21
        0x3bf0:(0xaa1503e0,0x940020ba), # bl C11Write
        0x3bf4:(0x9400209c,0xaa1503e0), # mov x0,x21
        0x3bf8:(0x5298e008,0x9400209b), # bl C11Read
        0x3bfc:(0x0b080376,0x1117c2b6), # add w22,w21,#0x5f0
        0x3c08:(0x320a0001,0x12097801), # and w1,w0,#~DCFG.LPM_CAP
        0x3db8:(0xf2c2000b,0xf2c0400b), # movk x11, #(64<<3), lsl #32
        0x3eb4:(0x52804003,0x52800803), # mov w3, #64
        0x3eec:(0x94000ae0,0x94000000|((rva_run-0x3eec)//4)),
        0x3f00:(0x97fff883,branch(0x3f00,'PlrAttach')),
        0x70a4:(0x97fffd0c,branch(0x70a4,'PlrSetup')),
        0xa370:(0xb900026b,branch(0xa370,'PlrRingCopy',False)),
        0x6174:(0xf940f268,0x14000000|((0x61e8-0x6174)//4))}
    for pos,(before,after) in edits.items():
        if struct.unpack_from('<I',stock,pos)[0]!=before:raise ValueError(hex(pos))
        struct.pack_into('<I',debug,pos,after)
    for rva in (0xf350,0xf358,0xf35c,0xf364):
        struct.pack_into('<I',debug,rva,0x14000000|((base-rva)//4))
    return bytes(debug),dict(filter='PlrUsbIo',source_sha256=sha((D/'PlrUsbIo.c').read_bytes()),
        code_sha256=sha(code),code_size=len(code),image_sha256=sha(debug),
        ep0=dict(order='DALEPENA, RUN, !DEVCTRLHLT, C.11 EP0',max_packet=64,
                 entry=hex(rva_run),instructions={hex(p):list(map(hex,v)) for p,v in edits.items()}))
