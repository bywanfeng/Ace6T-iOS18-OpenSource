#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check the exact EFI summaries, provider emitter, host and optional build receipt."""
import argparse
import hashlib
import json
from pathlib import Path
import runpy
import struct
import subprocess as sp
import sys
import tempfile
from unittest.mock import patch

HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[2]
WORK=ROOT/'work/full74'
PKG=ROOT/'port-full74/device/package'
sys.path[:0]=[str(WORK),str(ROOT/'tools')]
import plrloader as loader
import plrprogress
import plrlogprivacy as wire
from plr_c11_memory import REGIONS
if not __debug__: raise SystemExit('enable assertions')

def refuse(f,*args):
    try: f(*args)
    except (ValueError,RuntimeError): return
    raise AssertionError(f)

def adt_check(raw):
    seen=[]
    def walk(off,path):
        n,k=struct.unpack_from('<II',raw,off)
        assert 0<n<10000 and k<10000 and len(path)<128
        off+=8
        props={}
        for _ in range(n):
            key,sz=struct.unpack_from('<32sI',raw,off)
            off+=36
            key=key.rstrip(b'\0')
            sz &= 0xffffff
            if key in (b'AudioPdHeap',b'name'): assert key not in props
            props[key]=raw[off:off+sz]
            off+=(sz+3)&~3
        here=path+[props[b'name'].rstrip(b'\0')]
        if b'AudioPdHeap' in props:
            assert props[b'AudioPdHeap']==bytes(16)
            seen.append(here)
        for _ in range(k): off=walk(off,here)
        return off
    assert walk(0,[])==len(raw) and len(seen)==1
    assert seen[0][1:]==[b'chosen',b'memory-map']
    return '/chosen/memory-map/AudioPdHeap'

def run(tmp):
    assert loader.WINDOWS[1:7]==tuple(REGIONS.values())
    assert tuple(w[1]//4096 for w in loader.WINDOWS)==wire.RADIO_PAGES
    assert len(wire.RADIO_SPANS)==len(wire.RADIO_PAGES)==8
    flags=['-I',PKG,'-I',WORK/'fw','-O2','-Wall','-Wextra','-Werror','-Wconversion',
           '-fsanitize=address,undefined','-fno-sanitize-recover=all']
    exe=tmp/'map'
    sp.run(['xcrun','clang','-std=c11',*flags,HERE/'test-radio-map.c','-o',exe],check=True)
    sp.run([exe],check=True,cwd=tmp)
    lease=(PKG/'PlrBootLease.inc').read_text()
    emit=lease[lease.index('static void observeRadioMap('):lease.index('IOReturn takeBootLease()')]
    body=r'''
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "PlrLifetime.h"
#include "PlrRadioMap.h"
#define IOLog printf
'''+emit+r'''
int main() {
    unsigned char page[4096]={};
    PlrLifetime life{};
    PlrReceipt receipt{};
    life.epoch=112; life.key=771;
    observeRadioMap(page,life,receipt);
    PlrRadioMap map;
    plrRadioStart(&map);
    struct D {uint32_t type,pad; uint64_t start,virt,pages,attrs;} desc[8]{};
    for(unsigned i=0;i<8;i++) {
        desc[i].start=plrRadioWindows[i].at;
        desc[i].pages=plrRadioWindows[i].bytes/4096;
        desc[i].attrs=8;
    }
    plrRadioScan(&map,0,desc,sizeof(desc),sizeof(D),1);
    for (unsigned trial=0;trial<2;trial++) {
        if (trial) {
            desc[3].type=7;
            life.usbRx=desc[1].start;
            receipt.held[39].at=desc[4].start;
            receipt.held[39].bytes=4096;
            receipt.xnu={desc[7].start,4096};
        }
        plrRadioScan(&map,1,desc,sizeof(desc),sizeof(D),1);
        map.crc=plrRadioCrc(&map,life.epoch,life.key);
        memcpy(page+PLR_RMAP_AT,&map,sizeof(map));
        observeRadioMap(page,life,receipt);
    }
}'''
    sp.run(['xcrun','clang++','-std=c++17',*flags,'-x','c++','-','-o',exe],
           input=body,text=True,check=True)
    lines=sp.check_output([exe],cwd=tmp).splitlines()
    assert len(lines)==19 and max(map(len,lines))<254
    h=plrprogress.DeviceProgress()
    def report(): return h.report()['radio']['loader_map']
    h.feed(lines[0])
    assert not report()['records_complete'] and not report()['header']['valid']
    for line in lines[1:10]:
        h.feed(b'FXLOG 10.000 SpringBoard[1] '+line)
        assert not report()['header']['valid']
    for line in lines[1:10]:
        h.feed(line)
        v=wire.ui_metric(line)
        if 'id' in v[1]:
            assert v[1]['pages']==wire.RADIO_PAGES[v[1]['id']]
    good=report()
    assert good['records_complete'] and not good['missing'] and not good['incomplete_or_crossed']
    assert good['ownership']=='unverified'
    h.feed(lines[10])
    assert len(report()['missing'])==8
    for line in lines[11:]: h.feed(line)
    bad=report()
    assert bad['records_complete'] and bad['incomplete_or_crossed']==['dsm1','mpss','modem_dtb','gpu_ucode']
    assert [bad['windows'][s]['cross'] for s in bad['incomplete_or_crossed']]==[1024,0,256,512]
    for old,new in [(b'covered=1',b'covered=0'),(b'cross=0',b'cross=1'),(b'pages=512',b'pages=513'),
                    (b'seen=512',b'seen=511'),(b'id=0',b'id=8')]:
        assert old in lines[2] and not wire.ui_metric(lines[2].replace(old,new))
    h.feed(lines[11])
    assert not report()['records_complete']
    print('PASS real provider log decoder, repeated header, 40th held span, USB, XNU and missing/contradictory rows')

def check_local(tmp):
    sys.path.insert(0,str(ROOT/'work/mu-panel/provider'))
    import audit
    payload={'gpuaddon_checks':{'local_ui':True}}
    state=loader.check(payload)
    assert state['objects']==9
    assert 'work/volume-owner/PlrReceipt.h' in state['inputs']
    assert 'work/full74/fw/PlrLifetime.h' in state['inputs']
    driver=loader.DRIVER.read_bytes()
    refuse(loader.verify_driver,driver,False)
    refuse(loader.verify_driver,driver.replace(b'AudioPdHeap',b'XudioPdHeap'),True)
    refuse(loader.verify_driver,driver.replace(loader.SPANS,bytes(len(loader.SPANS))),True)
    damaged=json.loads(loader.encode(state))
    damaged['inputs']['work/full74/fw/PlrLifetime.h']='0'*64
    stale=tmp/'stale.json'
    stale.write_bytes(loader.encode(damaged))
    with patch.object(loader,'RECEIPT',stale): refuse(loader.check,payload)
    refuse(loader.check,{'gpuaddon_checks':{'local_ui':False}})
    old=WORK/'out/9cd56ad020ba9e18'
    boot=json.loads((old/'boot.json').read_bytes())
    with (old/'boot.img').open('rb') as f:
        f.seek(0x401000)
        fd=f.read(0x300000)
    assert hashlib.sha256(fd).hexdigest()==boot['firmware']
    v,=audit.volumes(fd,1)
    oldpe,=[p[16] for g,n,p in audit.files(v) if g==loader.GUID and n=='DarwinBoot']
    assert loader.verify_firmware(fd,audit,oldpe)['driver_sha256']==boot['darwinboot']
    assert len(oldpe)==71168 and b'AudioPdHeap' not in oldpe and loader.SPANS not in oldpe
    refuse(loader.verify_firmware,fd,audit,driver)
    refuse(loader.verify_driver,oldpe,True)
    a=runpy.run_path(str(ROOT/'tools/check-plr-cellular.py'))
    adt_check(a['read_payload'](old,boot)['kernel.macho.adt'])
    print('PASS R59 ADT placeholder, old compressed EFI mismatch, current %d dependency hashes and negative receipts'%len(state['inputs']))

if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('--local',action='store_true')
    opt=p.parse_args()
    with tempfile.TemporaryDirectory() as path:
        run(Path(path))
        if opt.local: check_local(Path(path))
