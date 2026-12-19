"""Integrate Qualcomm DTFramework with direct Mu DXE entry on PLR110."""
from pathlib import Path
import struct,hashlib
from cable import D,W,put,replace
V=D/'vendor/qualcomm'
U=D/'uefi/mu'
mod='macanPkg/PlrBoardDtDxe/PlrBoardDtDxe.inf'
dest=U/'Platforms/OnePlus/macanPkg/PlrBoardDtDxe'
src=V/'Library/BaseDtFrameworkLib'
def copy(p,out=None):
    q=dest/(out or p.name)
    q.parent.mkdir(parents=True,exist_ok=True)
    if not q.exists() or q.read_bytes()!=p.read_bytes():q.write_bytes(p.read_bytes())
for name in ['PlrBoardDtDxe.c','PlrBoardDtDxe.inf']:copy(D/name)
for h in (V/'Include').rglob('*.h'):
    if h.name!='DeviceTreeExtension.h':copy(h,h.relative_to(V/'Include'))
# C.11 stock UEFI +0x3f118, revision 1.3. GetBoolProp is directly after
# GetBooleanProp (0x90), not appended at 0x148 like upstream. This shifts
# GetStringPropList to 0xa0 and CacheOfSubnodes to 0x100 (Mailbox +0x411c).
# Layout only. Neither OEM code pointers nor the XBL runtime table are used.
header=(V/'Include/Protocol/DeviceTreeExtension.h').read_text()
boolean,=[line for line in header.splitlines(True) if line.strip().endswith(' FdtGetBoolProp;')]
anchor,=[line for line in header.splitlines(True) if line.strip().endswith(' FdtGetBooleanProp;')]
header=replace(replace(header,boolean,''),anchor,anchor+'  // PLR110 C.11 ABI (BOOT.MXF.2.5.3)\n'+boolean)
(dest/'Protocol').mkdir(exist_ok=True)
put(dest/'Protocol/DeviceTreeExtension.h',header)
for h in (V/'dtframework/inc').glob('*.h'):copy(h)
for h in (V/'dtframework/libs/DTBExtnLib').iterdir():
    if h.suffix in ('.c','.h'):copy(h)
copy(src/'DtFrameworkLibSupport.c')
copy(src/'Library/DtFrameworkLibSupport.h','Library/DtFrameworkLibSupport.h')
for h in (U/'Mu_Basecore/MdePkg/Library/BaseFdtLib/libfdt/libfdt').glob('*.h'):copy(h)
# Use upstream vtable and wrappers as-is. The HOB GUID differs between XBL
# versions. On fastboot entry there is no PEI instance, so skip that relay
# and supply the typed protocol to the DXE install call in the same module.
code=(src/'BaseDtFrameworkLib.c').read_text()
def extract(a,b):return code[code.index(a):code.index(b,code.index(a)+1)]
wrapped=(code[:code.index('#include')]+
         extract('STATIC_ASSERT (\n  sizeof (DTB_EXTN_NODE_HANDLE)','/**')+
         extract('STATIC INT32\nDtbExtnInitRootHandleForDriver','/**\n  Build a PEI GUID HOB')+
         'STATIC DTB_EXTN_PROTOCOL *PlrDtbMethods (VOID)\n{\n  STATIC DTB_EXTN_PROTOCOL DtbExtnProtocol;\n'+
         extract('  DtbExtnProtocol.Version','  //\n  // The HOB data')+
         '  return &DtbExtnProtocol;\n}\n')
put(dest/'QualcommProtocol.inc',wrapped)
# The only post-DDR Molokai DTB with the board's CPUCP/PDP mailbox definitions.
package=(D.parents[1]/'packages/ColorOS-C11-stock/xbl_config.img').read_bytes()
assert hashlib.sha256(package).hexdigest()=='8af73161f2461d4dd154170792adaae28470fafd6a0bdb1f9f5df7f4972fcb29'
assert package==(D.parents[1]/'device/images/xbl_config_a.img').read_bytes()[:len(package)]
off=0xf604
magic,size=struct.unpack_from('>II',package,off)
assert magic==0xd00dfeed and size==196112 and off+size<=len(package)
blob=package[off:off+size]
assert b'post-ddr\0' in blob and b'qcom,molokai\0' in blob and b'qcom,mailbox\0' in blob
put(dest/'XblPostDdr.inc',''.join(''.join('0x%02x,'%v for v in blob[i:i+32])+'\n' for i in range(0,size,32)))
print('XBL DT',size,hashlib.sha256(blob).hexdigest())
