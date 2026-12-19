"""Read selected compile-time PCDs and protocol identifiers from local package metadata."""
from pathlib import Path
import re
md=Path('work/uefi-dev/staging/uefi/mu/Mu_Basecore/MdePkg')
pkg=Path('work/ios18/ci/package/UniXNUPkg')
out=Path('work/full74/link/out')
dec=(md/'MdePkg.dec').read_text()+'\n'+(pkg/'UniXNUPkg.dec').read_text()
dsc=(pkg/'UniXNUPkg.dsc').read_text()
guids=['gEfiFileInfoGuid', 'gEfiGraphicsOutputProtocolGuid', 'gEfiLoadedImageProtocolGuid',
       'gEfiSimpleFileSystemProtocolGuid', 'gEfiBlockIoProtocolGuid', 'gEfiHobListGuid',
       'gUniXNULoaderProtocolGuid', 'gEfiGlobalVariableGuid', 'gEfiHiiFontProtocolGuid', 'gEfiSimpleTextOutProtocolGuid']
guids+=re.findall(r'^\s*(gEfi\w+Guid)\s*(?:##[^\n]*)?$',(md/'Library/UefiDevicePathLib/UefiDevicePathLibBase.inf').read_text(),re.M)
with (out/'Guids.inc').open('w') as f:
    for name in guids:
        [value]=re.findall(r'^\s*'+name+r'\s*=\s*({[^\n]+})',dec,re.M)
        assert len(re.findall('0[xX]',value))==11
        print('EFI_GUID',name,'=',value+';',file=f)
with (out/'Fixed.h').open('w') as f:
    print('#include <Base.h>\nextern CHAR8 *gEfiCallerBaseName;',file=f)
    for key in ['DebugPropertyMask','DebugPrintErrorLevel','DebugClearMemoryValue','FixedDebugPrintErrorLevel',
                'MaximumDevicePathNodeCount','MaximumAsciiStringLength','MaximumUnicodeStringLength','UefiLibMaxPrintBufferSize']:
        name='Pcd'+key
        pat=r'^\s*gEfiMdePkgTokenSpaceGuid\.'+name+r'\|(0x[\da-fA-F]+|\d+)'
        [(value,bits)]=re.findall(pat+r'\|UINT(8|32)\|',dec,re.M)
        if entries:=re.findall(pat,dsc,re.M):
            [value]=entries
        assert int(value,0)<2**int(bits)
        if key=='DebugPropertyMask':
            assert int(value,0)&3==3
        print(f'#define _PCD_GET_MODE_{bits}_{name} {value}U',file=f)
