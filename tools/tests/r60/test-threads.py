#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Use the staged Metal source and the real 120-byte diagnostic layout."""
from pathlib import Path
import subprocess as sp
import runpy
import tempfile
import os
import re
root=Path(__file__).resolve().parents[3]
plugin=root/'work/turnip/build-plugin-ios18/src-stage/AdrenoMetal'
device=root/'port-full74/device/package'
s=(plugin/'NativeBridgeMetalFrontend.mm').read_text()
plug=(plugin/'NativeAdrenoMetalPlugin.mm').read_text()
assert 'described' not in plug[plug.index('static void clientFailure('):plug.index('if (Gpu *gpu = makeGpu(port))',plug.index('static void clientFailure('))]
assert 'native-metal: failure %{public}s %{public}s' in plug and 'PLR_METAL_CLOCK' in plug
assert 'traceThread(1);}else plrNotRenderThread();' in s and 'if(plrMetalClock())traceThread(2);' in s
assert 'traceThread(3);' in s and 'tu_darwin_frame_diagnostic' in s
assert sorted(re.findall(r'PlrMetalScope plrElapsed\((\d+)\);',s))==list('01234567')
code=s[s.index('static void plrThreadStatus('):s.index('// Types 14/15')]
scope=s[s.index('struct PlrMetalScope {'):].split('\n};',1)[0]+'\n};\n'
head=r'''
#include "NativeGpuTrace.h"
#include "PlrGpuClients.hpp"
#include <atomic>
#include <pthread.h>
#include <cassert>
#include <cstdio>
#include <cstdint>
static uint64_t stamp=100, uid=0x1112223334ull;
static bool ok,server=true,fail;
static unsigned tries;
static bool (*gFrameTransport)(uint32_t,const void *,uint32_t);
static bool transmit(uint32_t method,const void *data,uint32_t bytes){
    assert(method==0x7102 && bytes==120);
    plrgpu::ThreadRecord r;
    memcpy(&r,data,sizeof(r));
    assert(plrgpu::validThread(r,plrgpu::Compositor) && r.value[0]==uid);
    tries++;
    return ok;
}
static bool nativeIsRenderServer(){return server;}
static bool plrMetalClock(){return true;}
static uint64_t nowUs(){return stamp;}
static bool diagOn(){return false;}
static bool gpuTraceOn(){return false;}
static int threadId(void *,uint64_t *out){if(fail)return -1; *out=uid;return 0;}
#define pthread_threadid_np(t,out) threadId(t,out)
#define os_log(domain,fmt,...) printf(fmt "\n",__VA_ARGS__)
'''
body=r'''
int main(){
    server=false;
    traceThread(1);
    server=true;
    traceThread(0);
    traceThread(1);
    plrNotRenderThread();
    gFrameTransport=transmit;
    traceThread(1);
    assert(!tries);
    stamp+=500000;
    traceThread(1);
    assert(tries==1);
    stamp+=500000;
    ok=true;
    traceThread(1);
    traceThread(1);
    assert(tries==2);
    fail=true;
    traceThread(2);
    fail=false;
    stamp+=500000;
    traceThread(2);
    traceThread(3);
    assert(tries==4);
    uid++;
    stamp+=5000000;
    traceThread(1);
    assert(tries==5);
    for(unsigned n=0;n<800;n++){
        PlrMetalScope scope(n%8);
        stamp+=n%37;
    }
}
'''
with tempfile.TemporaryDirectory() as tmp:
    exe=Path(tmp)/'test'
    sp.run([os.environ.get('CXX','clang++'),'-std=c++17','-O2','-fsanitize=address,undefined','-fno-sanitize-recover=all',
            '-Wall','-Wextra','-Werror','-I',plugin,'-I',device,'-x','c++','-','-o',exe],
           text=True,input=head+(scope+code).replace('%{public}','%')+body,check=True)
    rows=sp.check_output([exe]).splitlines()
diag=runpy.run_path(str(root/'tools/check-plr-ui.py'))['Diagnostics']()
for i,row in enumerate(rows):
    diag.feed(f'FXUI v1 us=11 src=1 pid=10 n={i+1} k=2 i=0 end=1 cut=0 '.encode()+row)
out=diag.summary()
assert len(rows)==808 and out['stream']['messages']==808
assert out['health']['gpu_status_counts']=={'1.1':1,'1.4':1,'1.3':1,'1.0':2,'2.2':1,'2.0':1,'3.0':1}
assert out['health']['gpu_threads']['1']['tid']==0x1112223335
assert len(out['peak_sample_us'])==8 and max(out['peak_sample_us'].values())==36
print('PASS staged Metal registration, absent transport, identity failure, refusal, retry, renewal, 64-bit TIDs and 800 scope events')
