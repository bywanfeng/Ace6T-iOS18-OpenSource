#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the actual R61 timer budget and feed its output to live/final readers."""
from pathlib import Path
import runpy
import subprocess
import tempfile

if not __debug__:
    raise SystemExit('assertions required')
root=Path(__file__).resolve().parents[3]
driver=root/'work/island/driver'
src=(driver/'PlrVolatileData.cpp').read_text()
stats=(driver/'PlrVolatileCore.hpp').read_text().split('struct PackStats {',1)[1].split('};',1)[0]
assert src.count('    void packIdle()')==1
body=src[src.index('    void packIdle()'):src.index('    IOReturn doEjectMedia')]
prefix=r'''
#include <cstdio>
#include <cassert>
#include <cstdint>
namespace plrdata { struct PackStats {
''' + stats + r'''
}; }
#define IOLog printf
static uint64_t now,us;
static unsigned mode,times;
static uint64_t plrDataUs(){return now;}
struct Device {
    int gate=1;
    bool online=true;
    struct Fake {
        bool packStep(int gate, bool on, plrdata::PackStats &r) {
            assert(on && gate);
            ++times; now+=us;
            if (mode==0) return false;
            if (mode==1) {++r.busy; return false;}
            r.scanned+=10;
            r.moved+=4;
            r.dropped+=2;
            return true;
        }
    } disk;
'''
suffix=r'''
};
int main(){
    Device d;
    now=100000;
    d.packIdle(); assert(times==1);
    times=0; mode=1;
    d.packIdle(); assert(times==1);
    times=0; mode=2;us=2500;
    d.packIdle(); assert(times==3);
    times=0; us=1;
    d.packIdle(); assert(times==1024);
}
'''
with tempfile.TemporaryDirectory() as folder:
    target=Path(folder)/'pack'
    subprocess.run(['clang++','-std=c++17','-O2','-Wall','-Wextra','-Werror',
                    '-fsanitize=address,undefined','-x','c++','-','-o',target],
                   input=prefix+body+suffix,text=True,cwd=folder,check=True)
    rows=subprocess.check_output([target],cwd=folder).splitlines()
assert len(rows)==3
api=runpy.run_path(str(root/'tools/check-plr-ui.py'))
wire=api['wire']
diag=api['Diagnostics']()
for line in rows:
    diag.feed(line)
    diag.feed(b'FXLOG 1.001 SpringBoard[1] '+line)
result=diag.summary()
samples=result['ram_capacity']['PLR rampack v1']['records']
assert len(samples)==3 and samples[0]['busy']==1 and samples[0]['moved']==0
assert samples[1]['moved']==12 and samples[1]['took_us']==7500
assert samples[2]['moved']==4096 and samples[2]['dropped']==2048 and samples[2]['took_us']==1024
latest=result['health']['device_observations']['ram']['latest']['rampack']
assert latest==wire.ui_metric(rows[2])[1]
for before,after in ((b'4096',b'4097'),(b'10240',b'40'),(b'2048',b'5000'),(b'busy=0',b'busy=2')):
    assert before in rows[2] and not wire.ui_metric(rows[2].replace(before,after))
print('PASS idle, contention, deadline, 1024 slices, live and final observers, quoted events')
