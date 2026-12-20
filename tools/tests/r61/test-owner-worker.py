#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build the PLR110 serial consumer against pinned sources. No device I/O."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import runpy
import shutil
import subprocess as sp
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
DEVICE = ROOT/'port-full74/device'
ACE = ROOT/'work/board/pinned/UniXNU-ace6t-ios27/board/package'
UNITS = ('PlrMpssWorker.cpp','PlrMpssClient.cpp','PlrModemRuntime.cpp','PongModemQrtr.cpp')
CALLS = {'_plr59_'+n for n in ('mpss_auth','attach','poll','stop','qmux_bind','qmux_submit','qmux_take')}
PMIC = {'_plr61_mpss_'+n for n in ('enter','pump','leave')}


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(*cmd, quiet=False, **kw):
    return sp.run(cmd, cwd=TMP, check=True, stdin=sp.DEVNULL, env=ENV,
                  stdout=sp.PIPE if quiet else None, text=True, timeout=120, **kw).stdout


def stage():
    run(sys.executable, '-B', DEVICE/'scripts/plr_peripherals.py',
        '--stage-only', STAGE, '--ace', ACE, quiet=True)
    for f in ('PlrMpssWorker.cpp','PlrMpssWorker.hpp','PlrMpssClient.cpp',
              'PlrMpssOwner.hpp','PlrModemRuntime.cpp'):
        assert sha(STAGE/f) == sha(DEVICE/'package'/f), f
    code = (STAGE/'Ace6tPmicPower.cpp').read_text()
    bus = (STAGE/'PlrPmicSmemBus.h').read_text()
    assert 'auto_start=0' in bus
    assert all(code.count(s[1:]+'()') == 2 for s in PMIC)
    assert 'PLR_PMIC_MPSS_SERIAL' in code.splitlines()[0]
    (TMP/'observer.inc').write_text(bus[bus.index('    unsigned observeMpss('):
                                      bus.index('    int open(uint16_t remoteHost)')])
    (TMP/'worker.inc').write_text(code[:code.index('// SPDX-License-Identifier:')]+code[code.index('namespace {'):
                                      code.index('Ace6tPmicPowerState ace6t_pmic_power_state')])
    (TMP/'kern').mkdir()
    (TMP/'IOKit').mkdir()
    (TMP/'IOKit/IOLib.h').write_text('#pragma once\n')
    (TMP/'kern/thread.h').write_text('''#pragma once
using thread_t=void *;
inline thread_t current_thread() { static thread_local unsigned token; return &token; }
''')
    (TMP/'kern/clock.h').write_text('''#pragma once
#include <stdint.h>
extern uint64_t simulatedMs;
inline uint64_t mach_absolute_time() { return simulatedMs * 24000; }
inline void absolutetime_to_nanoseconds(uint64_t t, uint64_t *ns) { *ns=t/24*1000; }
''')


def host():
    run(os.environ.get('CXX','clang++'), '-std=c++17','-O1','-fno-rtti','-fno-exceptions',
        '-Wall','-Wextra','-Werror','-pthread','-fsanitize=address,undefined',
        '-fno-sanitize-recover=all','-I',STAGE,'-I',TMP,'-I',ACE,'-I',HERE.parent/'r58',
        *(STAGE/f for f in UNITS), HERE/'test-owner-worker.cpp','-o',TMP/'worker')
    run(TMP/'worker')


def empty_mailbox():
    # Keep the R60 seven-day timing and exact log assertions. Use the real
    # C owner-size definition and enable the generated serial pump this time.
    fixture=(HERE.parent/'r60/test-mpss-worker.cpp').read_text()
    marker='static unsigned plr59_owner_bytes() { return sizeof(plrmpss::Owner); }'
    assert fixture.count(marker)==1
    (TMP/'empty.cpp').write_text(fixture.replace(marker,'extern "C" unsigned plr59_owner_bytes();'))
    rt=(STAGE/'PlrModemRuntime.cpp').read_text()
    (TMP/'runtime.inc').write_text(rt[rt.index('namespace {'):])
    run(os.environ.get('CXX','clang++'), '-std=c++17','-O1','-fno-rtti','-fno-exceptions',
        '-Wall','-Wextra','-Werror','-pthread','-fsanitize=address,undefined',
        '-fno-sanitize-recover=all','-I',STAGE,'-I',TMP,'-I',ACE,
        *(STAGE/f for f in UNITS if f!='PlrModemRuntime.cpp'),TMP/'empty.cpp','-o',TMP/'empty')
    report=run(TMP/'empty',quiet=True)
    assert '14311404 polls, 201544 PMIC sends, 62 checkpoints + 1 change' in report,report
    print('PASS empty mailbox + enabled serial pump. '+report.strip())


def target(base, full):
    # Only trusted, local XNU records from the selected build. All fresh
    # members and any replacement archive live under this temporary tree.
    recipe=Path(json.loads((base/'port-full74/resolved.json').read_bytes())['output'])/'tree/build/plr-touch/build.json'
    assert recipe.resolve().is_relative_to((base/'port-full74/out').resolve())
    records=json.loads(recipe.read_bytes())['records']
    compiler=Path(run('xcrun','-f','clang',quiet=True).strip()).resolve()
    objects=[]
    def names(p, flags):
        return set(run('xcrun','nm',flags,p,quiet=True).splitlines())

    # No host shim directory in the target include path or current directory.
    target_dir=TMP/'arm64e'
    target_dir.mkdir()
    combined=target_dir/'partial.o'
    for f in (*UNITS,'Ace6tPmicPower.cpp'):
        template='PlrMpssClient.cpp' if f=='PlrMpssWorker.cpp' else f
        rec,=[r for r in records if Path(r['source']).name==template]
        source=Path(rec['source'])
        assert sha(source)==rec['sha256'] and sha(Path(rec['recipe']))==rec['record_sha256']
        argv=[str(Path(rec['recipe']).parent) if x=='.' else x for x in rec['args']]
        assert Path(argv[0]).resolve()==compiler and argv[1]=='-xc++' and argv[2]==str(source)
        assert argv[3]=='-o' and argv.count('-o')==1 and argv.count('-c')==1
        assert '--target=arm64e-apple-ios18.6.0' in argv and argv[argv.index('-arch')+1]=='arm64e'
        assert not any(x.startswith(('-M','-fmodule','-serialize','-save','-fprofile','-fcoverage',
                      '-index','-emit','@','-fplugin','-MJ','-load','-plugin','-dependency-file')) for x in argv)
        obj=(target_dir/f).with_suffix('.o')
        argv[2],argv[4]=str(STAGE/f),str(obj)
        if f=='PlrMpssWorker.cpp':
            argv+=['-Wframe-larger-than=1024']
        sp.run(argv,cwd=target_dir,env=ENV,check=True,stdin=sp.DEVNULL,timeout=120)
        objects.append(obj)
        imports=names(obj,'-uj')
        if f=='PlrMpssWorker.cpp':
            assert {s for s in imports if s.startswith('_plr59_')}==CALLS
            assert PMIC<=names(obj,'-gj')
            assert '_plr_mpss_glink_init' not in imports
            assert '__mod_init_func' not in run('xcrun','otool','-l',obj,quiet=True)
        if f=='Ace6tPmicPower.cpp':
            assert PMIC<=imports
            assert {s for s in imports if s.startswith('_plr59_')}=={'_plr59_owner_bytes'}
            assert b'auto_start=0' in obj.read_bytes()
        print(f'arm64e {obj.name} bytes={obj.stat().st_size} sha256={sha(obj)}')
    run('xcrun','ld','-r','-arch','arm64e','-platform_version','ios','18.6','18.6',
        '-o',combined,*objects[:-1])
    external=names(combined,'-uj')
    assert external <= {'___stack_chk_guard','___stack_chk_fail','_memcpy','_memmove','_bzero','_memset',
                        '_current_thread','_mach_absolute_time','_absolutetime_to_nanoseconds'},external
    assert CALLS|PMIC<=names(combined,'-gj')
    print('PASS arm64e MPSS partial link, imports',sorted(external))
    if not full:
        return
    # Reuse the existing sandboxed link runner. First verify the unmodified
    # baseline, including its known static-if instruction fixups. Then replace
    # all five members in a COPY and use the original XNU force-load policy.
    link=runpy.run_path(str(base/'tools/check-plr-bridge.py'))
    t=link['Target'](target_dir)
    assert t.folder==recipe.parent
    print('baseline',t.link('baseline'))
    archive=target_dir/'libPlrTouch.a'
    original=t.folder/archive.name
    shutil.copyfile(original,archive)
    run('xcrun','ar','-rs',archive,*objects)
    members=run('xcrun','ar','-t',archive,quiet=True).splitlines()
    for obj in objects:
        assert members.count(obj.name)==1
        data=sp.check_output(['xcrun','ar','-p',archive,obj.name],cwd=target_dir,env=ENV)
        body=obj.read_bytes()
        assert data in (body,body+b'\n'*(-len(body)%8))
    before='-Wl,-force_load,'+str(original)
    assert t.archives.count(before)==1
    t.archives[t.archives.index(before)]='-Wl,-force_load,'+str(archive)
    dest=target_dir/'worker.macho'
    cmd=[*t.flags[:-1],'-Wl,-filelist,'+str(t.listfile),*t.trailing,'-o',dest,t.flags[-1],*t.archives]
    result=t.run(cmd,t.directory)
    if result.returncode:
        raise RuntimeError(result.stdout[:2000])
    assert not names(dest,'-uj')
    final=names(dest,'-gj')
    assert PMIC|CALLS|{'_plr_mpss_glink_send','_qcom_glink_send'}<=final
    assert any('UimWorker4post' in s for s in final)
    t.verify()
    print('PASS isolated XNU 22G100 link',dict(bytes=dest.stat().st_size,sha256=sha(dest),
          warnings=result.stdout.count('warning:'),undefined=0,auto_start=False,
          packaged=False,hardware_checked=False))


if __name__ == '__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--pong',type=Path,default=os.environ.get('PLR_PONG_DIR',
                   ROOT/'work/r58-scratch/bridge/sources/pong'))
    p.add_argument('--target',action='store_true',help='also compile arm64e objects and partially link')
    p.add_argument('--full',action='store_true',help='also relink an existing local 22G100 XNU in scratch')
    p.add_argument('--build-root',type=Path,default=ROOT,help='trusted XNU recipe tree for --target/--full')
    args=p.parse_args()
    if not __debug__:
        p.error('Python assertions must be enabled')
    with tempfile.TemporaryDirectory(prefix='plr-uim-') as d:
        TMP=Path(d).resolve()
        STAGE=TMP/'staged'
        ENV=dict(os.environ,TMPDIR=str(TMP),CLANG_MODULE_CACHE_PATH=str(TMP/'cache'),
                 PLR_PROJECT_ROOT=str(ROOT),PLR_MPSS_CLIENT='1',PLR_PONG_DIR=str(args.pong.resolve()),
                 PYTHONDONTWRITEBYTECODE='1')
        stage()
        host()
        empty_mailbox()
        if args.target or args.full:
            target(args.build_root.resolve(),args.full)
