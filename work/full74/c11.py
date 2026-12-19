"""Use the handset's actual C.11 DXE protocols in the private RAM FV."""
from pathlib import Path
import sys, json, re
from uuid import UUID
from cable import D,W,put,replace
sys.path.insert(0,str(W/'mu-panel/provider'))
import audit as a
sys.path.pop(0)
stock=a.STOCK.read_bytes()
pkg=(D.parents[1]/'packages/ColorOS-C11-stock/uefi.img').read_bytes()
if a.sha(stock)!=a.STOCK_SHA or not stock.startswith(pkg) or stock[len(pkg):].strip(b'\0'):
    raise ValueError('C.11 package differs from the measured uefi_a')
volumes=a.volumes(stock,2)
entries=[x for vol in volumes for x in a.files(vol)]
def entry(name):
    row,=[e for e in entries if e[1]==name]
    return row
order=next(parts[25] for guid,title,parts in entries if guid==a.ORDER)
def index(name):
    pos=order.index(UUID(entry(name)[0]).bytes_le)
    if pos%16:raise ValueError(name)
    return pos//16
board='Binaries/macan/QcomPkg/Drivers/'
origin='Binaries/PLR110-C11/'
root=D/'uefi/mu'
pins={}
def usb0_detach(raw):
    # C.11 UsbConfigDxe owns this domain. Its ExitBootServices callback
    # must pass the same 32-bit USB0 key to HAL Detach that Attach saved.
    # Keep the controller stop, HAL ownership checks and domain teardown.
    if (a.sha(raw)!='3a797d3fe3d447c28eab01c29db8d60b8f4fdd892d4bd2e99a3300e615d6215c' or
        raw[0xfcdc:0xfce1]!=b'USB0\0' or raw[0x4234:0x4244].hex()!='0260a052e3031f2a080940f900013fd6' or
        raw[0x4d00:0x4d10].hex()!='e2031f2ae3031f2a080d40f900013fd6'):
        raise ValueError('unexpected C.11 USB0 protocol calls')
    return raw[:0x4d00]+raw[0x4234:0x4238]+raw[0x4d04:]

def stage(name):
    guid,title,parts=entry(name)
    raw=parts[16]
    target=root/origin/(name+'.efi')
    target.parent.mkdir(exist_ok=True)
    if not target.exists() or target.read_bytes()!=raw:target.write_bytes(raw)
    pins[name]=dict(sha256=a.sha(raw),guid=guid,stock_index=index(name))
    return raw
def install(s,normal):
    for name in ['MailboxDxe','QcomScmiDxe','UsbfnDwc3Dxe','UsbDeviceDxe','UsbConfigDxe']:
        guid,_,parts=entry(name)
        old=board+name+'/'+name+'.efi'
        if (root/old).with_suffix('.depex').read_bytes()!=parts[19]:
            raise ValueError('DEPEX mismatch '+name)
        raw=stage(name)
        debug_name=origin+name+'.efi'
        if name=='UsbfnDwc3Dxe':
            import usb_debug
            image,pins[name]['io_trace']=usb_debug.build(raw)
        elif name=='UsbConfigDxe':
            image=usb0_detach(raw)
            pins[name]['usb0_detach']=dict(key='0x03000000',offset='0x4d00',sha256=a.sha(image))
        if name in ('UsbfnDwc3Dxe','UsbConfigDxe'):
            debug_name=origin+name+'.debug.efi'
            target=root/debug_name
            if not target.exists() or target.read_bytes()!=image:target.write_bytes(image)
        for doc in (s,normal):
            if doc.count(guid.upper())!=1:raise ValueError('unexpected GUID '+name)
        s=replace(s,old,debug_name)
        normal=replace(normal,old,debug_name)
    bridge=stage('ShmBridgeDxeLA')
    scm=stage('ScmDxeCompat')
    mbox=entry('MailboxDxe')[2][16]
    if not (bridge[0x7068:0x7078]==scm[0xc0a8:0xc0b8]==UUID('9c1eb71f-dd6c-4ed5-9f6a-5cc0ca789f16').bytes_le and
            scm[0xc098:0xc0a8]==mbox[0x9088:0x9098]==UUID('77ed108d-8524-4b8b-9d2e-34987aecb9c1').bytes_le):
        raise ValueError('unmatched SCM or shared-memory protocol')
    if (root/board/'ShmBridgeDxe/ShmBridgeDxeLA.efi').read_bytes()!=bridge:
        raise ValueError('shared memory driver mismatch')
    # Move the existing provider, do not install a second copy.
    i=s.index('  FILE DRIVER = '+pins['ShmBridgeDxeLA']['guid'].upper())
    j=s.index('  }\n',i)+4
    block=s[i:j]
    s=s[:i]+s[j:]
    provider=('  FILE DRIVER = '+pins['ScmDxeCompat']['guid'].upper()+' {\n'
              '    SECTION PE32 = '+origin+'ScmDxeCompat.efi\n'
              '    SECTION UI = "ScmDxeCompat"\n  }\n')
    anchor='  FILE DRIVER = '+pins['MailboxDxe']['guid'].upper()
    s=replace(s,anchor,block+provider+anchor)
    normal=replace(normal,anchor,provider+anchor)
    put(D/'c11-provenance.json',json.dumps(dict(uefi_a=a.STOCK_SHA,package=a.sha(pkg),drivers=pins),indent=2)+'\n')
    return s,normal
