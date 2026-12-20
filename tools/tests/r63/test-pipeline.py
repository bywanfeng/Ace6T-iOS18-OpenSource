#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build actual async method bodies against an intentionally blocked synchronous compiler."""
import os, re, subprocess as sp, tempfile
from pathlib import Path

if not __debug__: raise SystemExit('assertions required')
root=Path(__file__).resolve().parents[3]
patch=root/'port-full74/device/patches/adrenometal/plr-async-pipelines.patch'
code=(root/'work/ios18/AdrenoMetal-bfb49d4/NativeBridgeMetalFrontend.mm').read_text()
with tempfile.TemporaryDirectory() as td:
    w=Path(td)
    f=w/'NativeBridgeMetalFrontend.mm'
    f.write_text(code)
    for p in ('0001-quartzcore-sites-per-dyld-shared-cache.patch','zz-backboardd-diag-and-no-dup2.patch',
              'plr-d74-a829.patch','plr-icon-cpu.patch','plr-interaction-time.patch',
              'plr-portrait-reflection.patch',patch.name):
        s=(patch.parent/p).read_text()
        a=s.find('--- a/NativeBridgeMetalFrontend.mm\n')
        if a<0: continue
        if p==patch.name: old=f.read_text()
        diff=s[a:].split('\n--- ',1)[0].split('\ndiff --git ',1)[0]+'\n'
        sp.run(['patch','-p1','--batch','--fuzz=0'],input=diff,cwd=w,text=True,check=True,stdout=sp.DEVNULL)
    for current,source in enumerate((old,f.read_text())):
        result=re.findall(r'(?m)^- \(void\)new(?:Render|Compute)PipelineStateWith[^{};]+?completionHandler:[^;{]+?\{\n.*?^}',source,re.S|re.M)
        assert len(result)==7
        helper=source[source.index('// PLR63 compile'):source.index('// End PLR63')] if current else ''
        fixture=Path(__file__).with_name('test-pipeline.mm').read_text().replace('// METHODS', '\n'.join(result)).replace('// HELPERS',helper)
        exe=w/'pipeline'
        args=['xcrun','clang++','-std=c++17','-fobjc-arc','-Werror','-O1','-x','objective-c++','-',f'-DNEW={current}']
        sp.run([*args,'-framework','Foundation','-framework','Metal','-o',exe,
                '-fsanitize=address,undefined','-fno-sanitize-recover=all'],input=fixture,text=True,check=True)
        sp.run([exe],timeout=12,check=True)
    sdk=sp.check_output(['xcrun','--sdk','iphoneos','--show-sdk-path'],text=True).strip()
    sp.run([*args,'-target','arm64e-apple-ios18.0','-isysroot',sdk,'-fsyntax-only'],input=fixture,text=True,check=True)
