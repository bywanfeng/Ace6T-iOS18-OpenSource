from pathlib import Path
import os,json,shutil,hashlib
D=Path(__file__).resolve().parent
R=D.parents[1]
s=R/'port-d74'
d=R/'port-full74'
def edit(src,dst,pairs):
    x=src.read_text()
    for a,b in pairs:
        assert x.count(a)==1,a
        x=x.replace(a,b)
    if not dst.exists() or dst.read_text()!=x:dst.write_text(x)
def board(name,pairs):edit(s/'device'/name,d/'device'/name,pairs)
board('scripts/build-plr-volumes.py',[("project/'work/fw-d74'", "project/'work/full74/fw'"),("project/'work/volume-owner/PlrReceipt.c'", "project/'work/full74/fw/PlrReceipt.c'")])
board('package/PlrVolumeProvider.cpp',[
    ('#include "PlrVolumeLease.hpp"','#include "PlrVolumeLease.hpp"\n#include "PlrLifetime.h"'),
    ('    #include "PlrVolumeAcquire.inc"','    #include "PlrBootLease.inc"'),
    ('auto rc=acquirePlatform();','auto rc=takeBootLease();'),
    ('if(requested && rc!=kIOReturnSuccess)IOLog("PLR platform volume acquisition %x\\n",rc);','if(requested && rc!=kIOReturnSuccess){ IOLog("PLR boot lease failure %x\\n",rc); break; }')])
# The baseline XNU source and RELEASE flags are identical. Reuse its real KPI reference.
assert (d/'device/patches/xnu/series').read_bytes()==(s/'device/patches/xnu/series').read_bytes()
for line in (s/'device/patches/xnu/series').read_text().splitlines():
    assert (d/'device/patches/xnu'/line).read_bytes()==(s/'device/patches/xnu'/line).read_bytes()
out=Path(json.loads((s/'resolved.json').read_text())['output'])
ref=out/'tree/build/xnu/fileset-reference/mach.release.bcm2837.unstripped.noctf'
script=d/'device/scripts/plr-reference.sh'
script.write_text('''#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/xnu/fileset-reference
src="$PLR_PROJECT_ROOT/'''+str(ref.relative_to(R))+'''"
test "$(shasum -a 256 "$src" | cut -d' ' -f1)" = "'''+hashlib.sha256(ref.read_bytes()).hexdigest()+'''"
cp "$src" build/xnu/fileset-reference/
meta="$(dirname "$src")/../fileset-reference-lto"
cp "$meta/comparison.json" "$meta/public-kpi.exp" build/xnu/fileset-reference/
''')
edit(R/'work/volume-owner/PlrReceipt.c',D/'fw/PlrReceipt.c',[
   ('#include "PlrReceipt.h"','#include "PlrLifetime.h"'),
   (' || PlrFwRead(a+40,8)!=v.at',''),
   ('    if(!row || !height || row>UINT64_MAX/height || row*height!=v.size)return 0;', '''    if(!PlrFwRead(a+40,8)){
        if(v.at!=PLR_PANEL_AT || v.size!=PLR_PANEL_LEN)return 0;
        for(unsigned i=40;i<88;i++)if(a[i])return 0;
    }else if(PlrFwRead(a+40,8)!=v.at || !row || !height || row>UINT64_MAX/height || row*height!=v.size)return 0;'''),
   ('PlrFwWrite(p,8,PLR_RECEIPT_TAG);','PlrFwWrite(p,8,PlrFwRead((const uint8_t *)args+40,8)?PLR_RECEIPT_TAG:0x325047524c50584eULL);'),
   ('PlrFwRead(p,8)!=PLR_RECEIPT_TAG','PlrFwRead(p,8)!=(PlrFwRead((const uint8_t *)args+40,8)?PLR_RECEIPT_TAG:0x325047524c50584eULL)')])
