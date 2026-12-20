#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the same clock, contact and histogram code used by the framebuffer."""
from pathlib import Path
import runpy
import subprocess as sp
import tempfile

if not __debug__: raise SystemExit('assertions required')
here=Path(__file__).resolve().parent
root=here.parents[2]
pkg=root/'port-full74/device/package'
ui=runpy.run_path(str(root/'tools/check-plr-ui.py'))
decode=ui['wire'].ui_metric
src=(pkg/'PlrDisplay.cpp').read_text()
emitter=src[src.index('    for(unsigned k=0;k<PaceKinds;++k)'):src.index('    for(unsigned k=0;k<3;++k)')]
test=r'''
#include <cassert>
#include <cstdio>
#include <thread>
#include <atomic>
#include "PlrSwipe.hpp"
#include "PlrCadence.hpp"
using namespace plrdisplay;
#define IOLog std::printf
static Cadence cadence;
static GapPoll gapPoll;
static void dump(){
    gapPoll.sample++;
''' + emitter + r'''
}
int main(){
    HidHistory h{};
    h.push(10,1);h.push(22,2);h.push(33,2);h.push(44,3);
    h.push(51,1);h.push(53,2);
    unsigned a=7,b=0;
    assert(h.before(9,&a).ticks==0 && !a);
    assert(h.before(30,&a).sequence==2 && a==1);
    assert(h.before(45,&b).phase==3 && !b);
    assert(h.before(53,&b).sequence==6 && b==5);
    for(unsigned i=0;i<200;++i)h.push(54+i,2);
    assert(!h.before(13,&b).sequence && !b);
    assert(h.before(220,&b).ticks==220 && b==5);
    cadence.retire(1,99000,99500,100000,a,2,99000);
    cadence.retire(2,107000,107500,108333,a,2,108000);
    cadence.retire(3,140000,140050,141667,b,2,141000); // new gesture
    cadence.retire(4,200000,200050,201667,b,2,141000); // old movement
    cadence.retire(5,210000,210150,211667,b,2,210000);
    cadence.retire(6,1400000,1400100,1411667,b,2,1410000); // moves spanned stall
    cadence.retire(8,1420000,1420010,1420100,b,2,1420000); // blank or dropped predecessor
    cadence.retire(9,1420000,1420010,1420099,b,2,1420000); // reversed
    cadence.retire(9,1420300,1420350,1420400,0,3,1420300);
    cadence.scaled(true,3300,1390,1450);
    cadence.scaled(false,3500,1350,1460);
    assert(cadence.metric[AllFrames].v.total==6);
    auto &drag=cadence.metric[DragFrames].v;
    assert(drag.total==2 && drag.bins[0]==1 && drag.bins[7]==1 && drag.sum==1208333);
    assert(cadence.metric[PanelStores].v.total==1);
    dump();dump();
    PaceSeries s{};
    std::atomic<bool> live{true};
    std::thread worker([&]{ for(unsigned i=0;i<200000;++i)s.add(true,1000); live=false; });
    do {
        PaceValues view{};
        if(s.read(view)){
            assert(view.bins[0]==view.total && view.sum==view.total*1000ULL);
            assert(view.peak==(view.total?1000u:0u));
        }
    }while(live);
    worker.join();
    assert(s.v.total==200000);
    s.v.total=UINT32_MAX;
    s.add(false,1);
    assert(s.v.total==UINT32_MAX);
    s.v.total=0;s.v.sum=UINT64_MAX;
    s.add(false,1);
    assert(s.v.total==0);
}
'''
with tempfile.TemporaryDirectory() as tmp:
    exe=Path(tmp)/'cadence'
    sp.run(['xcrun','clang++','-x','c++','-','-std=c++17','-O2','-Wall','-Wextra','-Werror',
            '-fsanitize=address,undefined','-fno-sanitize-recover=all','-I',pkg,'-pthread','-o',exe],
           text=True,input=test,check=True)
    lines=sp.check_output([exe],timeout=20).splitlines()
    assert len(lines)==12
    diag=ui['Diagnostics']()
    for line in lines:
        assert len(line)<=254 and decode(line),line
        diag.feed(line)
    for line in lines[:6]:diag.feed(line)
    for line in (b'PLR touchstat v1 n=1 kind=1 total=3 bins=1,2,0,0,0,0,0 peak_us=1999',
                 b'PLR touchstat v1 n=1 kind=1 total=3 bins=1,2,0,0,0,0,0 peak_us=1999',
                 b'PLR touchstat v1 n=3 kind=1 total=1 bins=0,0,0,0,0,0,1 peak_us=34000',
                 b'PLR touchstat v1 n=1 kind=0 total=0 bins=0,0,0,0,0,0,0 peak_us=0',
                 b'PLR touchmark v1 n=3 hid=42 attn_us=1000 read_us=1024 hid_us=1100 skipped=0 unpaired=0',
                 b'PLR acredit v1 ms=250 online=3 tx40=2 gpr=1024 need=3952 sent=0'):
        assert decode(line)
        diag.feed(line)
    for line in (lines[0]+b' spurious',lines[0].replace(b'total=6',b'total=5'),
                 b'PLR touchstat v1 n=1 kind=1 total=3 bins=1,2,0,0,0,0,0 peak_us=2000',
                 b'PLR touchstat v1 n=1 kind=1 total=3 bins=1,2,0,0,0,0,0 peak_us=0',
                 b'PLR touchmark v1 n=1 hid=42 attn_us=11 read_us=10 hid_us=14 skipped=0 unpaired=0',
                 b'PLR pace v1 n=1 kind=0 total=1 sum_us=17800 peak_us=17800 bins=1,0,0,0,0,0,0,0'):
        assert not decode(line)
    info=diag.summary()
    assert info['touch_batches_us']['accepted_hid_interval']==dict(total=4,bins=[1,2,0,0,0,0,1],
                                                                  last_batch=3,missing=1,peak_us=34000)
    pace=info['retirement_and_cost_us']
    assert pace['moving_at_both_ends']['total']==2 and pace['moving_at_both_ends']['n']==2
    assert pace['moving_at_both_ends']['mean_us']==604166.5
    assert pace['all_adjacent']['total']==6 and pace['paired_store']['total']==1
    print('PASS six cumulative series, active gestures, idle, long stall, blank, ABA, 200000 concurrent updates, emitter and reader')
