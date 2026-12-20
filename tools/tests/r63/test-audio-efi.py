#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the production DarwinBoot ADT parser, allocation and EBS seal on RAM fixtures."""
import os
from pathlib import Path
import re
import runpy
import shutil
import subprocess as sp
import sys
import tempfile

HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[2]
PKG=ROOT/'port-full74/device/package'
base=runpy.run_path(str(HERE.parent/'r60/test-heap.py'))
if not __debug__:
    sys.exit("requires assertions")

with tempfile.TemporaryDirectory() as temp:
    scratch=Path(temp)
    out=scratch/'work/full74'
    (out/'fw').mkdir(parents=True)
    (out/'link').mkdir()
    for name in ('port-full74','work/fw-d74','work/fw-link74','work/plr-cable'):
        (scratch/name).symlink_to(ROOT/name)
    for name in ('darwin.py','cable.py','PlrUsbWait.h'):
        shutil.copyfile(ROOT/'work/full74'/name,out/name)
    sp.run([sys.executable,'-B',out/'darwin.py'],check=True,cwd=out,env=dict(os.environ,PLR_LOCAL_DIAG='1'))
    s=(out/'fw/DarwinBoot-PLR.c').read_text()
    parse=s[s.index('STATIC\nBOOLEAN\nAdtNode ('):s.index('STATIC\nBOOLEAN\nValidTrustCaches (')]
    assert s.index('audioLease.rawCount=') < s.index('PlrAudioSeal(') < s.index('gBS->ExitBootServices (mImage, Key)') < s.index('TreeAddress+PlrAudioOffset')
    assert 'gBS->FreePages(AudioDmaAddress, EFI_SIZE_TO_PAGES(PlrAudioPoolBytes))' in s
    pinned=base['pinned']
    consts='\n'.join(re.findall(r'^#define DARWIN_INPUT_(?:COUNT|RECORD_SIZE)\s+\d+$',
                                 (pinned/'LoaderInputs.h').read_text(),re.M))
    # Use the same inert recording service as the historical heap test, with
    # this allocation's actual size, limit and a record of the CPU map query.
    pre=base['code'].split('static void WriteUnaligned64')[0]
    pre=pre.replace('next,addr','next').replace('==768','==211').replace('==UINT32_MAX','==0xc223ffffULL')
    pre=pre.replace('n==3*SIZE_1MB','n==211*4096')
    fw=(PKG/'PlrAudioFirmware.h').read_text()
    reserve=fw[fw.index('static UINTN PlrAudioOffset;'):fw.index('static int PlrAudioIdentityMap')]
    seal=fw[fw.index('static void PlrAudioSeal('):]
    fixture=r'''
#include "PlrAudioLease.h"
#define EFI_SUCCESS 0
#define PLR_FW_COUNT 40
typedef struct { UINT64 usbRx,usbTx,starts[40],sizes[40]; } PlrLifetime;
static const uint64_t heap=0xbc000000;
static uint64_t inaccessible;
static int PlrAudioIdentityMap(UINT64 p, UINT64 size) {
    assert((p==heap && size==PlrAudioPdBytes) || (p==next && size==PlrAudioPoolBytes));
    return p!=inaccessible;
}
'''
    unit=pre+consts+'\n'+fixture+reserve+seal+parse+(HERE/'test-audio-efi.c').read_text()
    exe=scratch/'efi'
    sp.run(['xcrun','clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
           '-fno-sanitize-recover=all','-I',pinned,'-I',PKG,'-x','c','-','-o',exe],input=unit,text=True,check=True)
    sp.run([exe],check=True,cwd=scratch)
