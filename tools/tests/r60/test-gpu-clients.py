#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise real counters, the staged Metal selection gate and local IOKit object."""
from pathlib import Path
import json
import os
import subprocess as sp
import sys
import tempfile
root=Path(__file__).resolve().parents[3]
pkg=root/'port-full74/device/package'
uc=(pkg/'PlrA829UserClient.cpp').read_text().split('IOReturn externalMethod(',1)[1]
assert uc.index('plr_last_hid(begin,&hidAt)')<uc.index('IOLockLock(gate)')
assert 'hidHistory.before(cutoff)' in (pkg/'PlrDisplay.cpp').read_text()
assert __debug__ and sys.argv[1:] in ([],['--local'])
with tempfile.TemporaryDirectory() as temp:
    dest=Path(temp)/'clients'
    args=[os.environ.get('CXX','clang++'),'-std=c++17','-I'+str(pkg),'-Wall','-Wextra','-Werror',
          '-pthread','-fsanitize=address,undefined','-fno-sanitize-recover=all','-O1']
    sp.run([*args,Path(__file__).with_suffix('.cpp'),'-o',dest],check=True)
    sp.run([dest],check=True)
    if sys.argv[1:]:
        plugin=root/'work/turnip/build-plugin-ios18/src-stage/AdrenoMetal'
        source=(plugin/'NativeAdrenoMetalPlugin.mm').read_text()
        body=source[source.index('static bool plrIconCpu('):source.index('static void plrMetalEvent(')]
        policy='#include "PlrGpuClients.hpp"\n#include "NativeGpuTrace.h"\n#include <cassert>\n'+body+'''
        static_assert(sizeof(NativeGpuTraceRecord)==sizeof(plrgpu::ThreadRecord));
        static_assert(offsetof(NativeGpuTraceRecord,value)==24 && GpuTraceThread==63 &&
                      NativeGpuTraceMethod==plrgpu::threadMethod);
        int main() {
            assert(plrIconCpu("iconservicesagent","1"));
            assert(!plrIconCpu("iconservicesagen","1") && !plrIconCpu("iconservicesagent","10"));
            assert(!plrIconCpu("backboardd","1") && !plrIconCpu("Preferences","1"));
            assert(!plrIconCpu("iconservicesagent",nullptr) && !plrIconCpu(nullptr,"1"));
        }'''
        sp.run([*args,'-I'+str(plugin),'-x','c++','-','-o',dest],input=policy,text=True,check=True)
        sp.run([dest],check=True)
        build=Path(json.loads((root/'port-full74/resolved.json').read_bytes())['output'])/'tree/build/plr-touch'
        rec=next(x for x in json.loads((build/'build.json').read_bytes())['records']
                 if Path(x['source']).name=='PlrA829UserClient.cpp')
        cmd=rec['args'].copy()
        assert cmd.count('-o')==1 and '--target=arm64e-apple-ios18.6.0' in cmd
        assert not any(a.startswith(('-M','-load','@','-save-temps')) for a in cmd)
        cmd[0]=sp.check_output(['xcrun','--find','clang'],text=True).strip()
        cmd[cmd.index('-o')+1]=str(dest)
        cmd[cmd.index(rec['source'])]=str(pkg/'PlrA829UserClient.cpp')
        cmd+=['-iquote',str(pkg),'-iquote',str(build/'plr-a829')]
        sp.run(cmd,cwd=Path(rec['recipe']).parent,check=True)
        symbols=sp.check_output(['nm','-u',dest],text=True)
        assert '_plr_ui_gpu_thread' in symbols and '_plr_last_hid' in symbols
        print('PASS built frontend opt-in, actual trace ABI and 22G100 arm64e UserClient',dest.stat().st_size)
