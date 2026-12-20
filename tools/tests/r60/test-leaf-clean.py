#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build only scratch copies of the exact driver units and run offline host checks."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import runpy
import shutil
import subprocess as sp
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
PKG = ROOT/'port-full74/device/package'
PIN = ROOT/'work/board/pinned'
ORIGINAL = PIN/'UniXNU-ace6t/package'
PRESENTER = runpy.run_path(str(PKG.parent/'scripts/plr_presenter.py'))
EXPECTED, adapt = PRESENTER['EXPECTED'], PRESENTER['adapt']
UNITS = ('PlrA829.cpp','Ace6tA829GmuDdr.cpp','PlrA829UserClient.cpp')
METHODS = runpy.run_path(str(ROOT/'scripts/macho_methods.py'))


def symbols(obj, defined):
    return {n for n,t,_,_ in METHODS['symtab'](obj)[0] if t&1 and not t&0xe0 and bool(t&14)==defined}


def compile_units(build, folder, env):
    clang = sp.check_output(['xcrun','--find','clang'],text=True).strip()
    recipe = json.loads((build/'build.json').read_bytes())
    results = {}
    for r in recipe['records']:
        name = Path(r['source']).name
        if name not in UNITS:
            continue
        args = r['args'].copy()
        assert args.count('-o')==1 and '--target=arm64e-apple-ios18.6.0' in args
        assert not any(s.startswith(('-M','@','-load','-plugin','-save-temps')) for s in args)
        args[0] = clang
        args[args.index('-o')+1] = '-'
        args[args.index(r['source'])] = str(folder/name)
        args.insert(1, '-I'+str(folder))
        args.extend(['-iquote',str(PKG)])
        c = sp.run(args,cwd=Path(r['recipe']).parent,capture_output=True,env=env)
        if c.returncode:
            raise RuntimeError(c.stderr.decode(errors='replace')[:2200])
        results[name] = c.stdout, c.stderr.count(b'warning:')
    assert len(results)==len(UNITS)
    return results


def arm64e(build, base, trial, env):
    a,b = compile_units(build,base,env),compile_units(build,trial,env)
    meta = {}
    for name in UNITS:
        x, warning = a[name]
        y, warning_new = b[name]
        assert warning_new <= warning
        funcs_a, funcs_b = symbols(x,False),symbols(y,False)
        assert funcs_a == funcs_b, (name, funcs_a ^ funcs_b)
        assert b'presenterRead' in y and b'presenterRead' not in x
        p = base/'unit.o'
        q = trial/'unit.o'
        p.write_bytes(x)
        q.write_bytes(y)
        slots=0
        for vtable in sorted(s for s in symbols(x,True) if s.startswith('__ZTV') and not s.endswith('MetaClass')):
            baseline = METHODS['dispatch'](p,vtable)
            candidate = METHODS['dispatch'](q,vtable)
            assert candidate == baseline
            slots += len(candidate)
        meta[name] = dict(original_bytes=len(x),candidate_bytes=len(y),
                          changed_imports=0,checked_slots=slots,
                          warnings=warning_new,sha256=hashlib.sha256(y).hexdigest())
    print('PASS real 22G100 arm64e units, unchanged imports, checked vtables')
    return meta


def hostshim(folder):
    # Mock IOKit descriptors, maps and cache maintenance only in this host build.
    # Keep production allocation logic, segment discovery, page walks, barriers,
    # rejection/rollback and lifetime transitions from the exact staged header.
    source = (folder/'Ace6tA829Buffers.h').read_text()
    source = '\n'.join(line for line in source.splitlines() if not line.startswith('#include <'))
    assert source.count('__asm__ volatile')==3
    source = source.replace('__asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");','hostClean(p);')
    source = source.replace('__asm__ volatile("dsb sy" ::: "memory");','hostBarrier();')
    assert '__asm__' not in source
    (folder/'HostBuffers.h').write_text(source+'\n')


def host(base, trial, env):
    out=[]
    for name, folder in [('baseline',base),('candidate',trial)]:
        hostshim(folder)
        exe = folder/'perf'
        args=['clang++','-std=c++17','-O2','-Wall','-Wextra','-Werror','-Wno-unused-parameter',
              '-fsanitize=address,undefined','-fno-sanitize-recover=all',
              '-I',folder,'-I',PKG,'-I',ROOT/'work/board/pinned/UniXNU-ace6t-ios27/board/package',
              HERE/'test-leaf-clean.cpp','-o',exe]
        if name=='candidate':
            args.append('-DCANDIDATE=1')
        sp.run(args,cwd=folder,env=env,check=True)
        rows = sp.check_output([exe],cwd=folder,env=env,text=True)
        out.append([json.loads(line) for line in rows.splitlines()])
    assert len(out[0]) == len(out[1]) >= 4
    for a,b in zip(*out):
        for key in a.keys()-{'map_lines','unmap_lines'}:
            assert a[key]==b[key], key
        for key in ('map_lines','unmap_lines'):
            assert b[key] <= a[key]
            if not b['private']:
                assert b[key] == a[key]
            elif b['segments'] == 3670:
                assert a[key] == 3670 and b[key] == 459
    print('PASS simulated allocation, ownership, PFNs, cache line coverage, limits, rollback, lost reset and pixels')
    assert len(out[0]) == 6
    assert [r['map_lines'] for r in out[0]] == [459,459,1530,3670,3670,3670]
    assert [r['map_lines'] for r in out[1]] == [459,459,459,459,459,3670]
    assert all(r['map_lines']==r['unmap_lines'] for rows in out for r in rows)
    print('PASS simulated clean operations per map and unmap, contiguous 459 -> 459, fragmented 3670 -> 459, non-presenter 3670 -> 3670')


def reference(name):
    if name == 'PlrA829.cpp':
        return (PKG/name).read_text()
    source = (ORIGINAL/name).read_text()
    if name == 'Ace6tA829Buffers.h':
        guard = '        const uint64_t id = ++serial;'
        assert source.count(guard) == 1
        source = source.replace(guard, '        if (serial == 0x8290u - 1 || serial == 0x53544154u - 1) ++serial;\n' + guard)
    return source


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--local',action='store_true',help='compile both sets of actual arm64e objects')
    parser.add_argument('--verify-stage',action='store_true',help='also require a fully adapted build tree')
    args=parser.parse_args()
    scratch=ROOT/'work/r60-scratch/session'
    scratch.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(dir=scratch) as d:
        temp=Path(d)
        base,trial = temp/'baseline',temp/'candidate'
        local=args.local or args.verify_stage
        if local:
            build=Path(json.loads((ROOT/'port-full74/resolved.json').read_bytes())['output'])/'tree/build/plr-touch'
            src=build/'plr-a829'
        for folder in (base,trial):
            folder.mkdir()
            if local:
                for path in [*src.glob('*.h'),*(src/u for u in UNITS)]:
                    shutil.copyfile(path,folder/path.name)
            else:
                shutil.copyfile(PIN/'ArmSmmu4K/ArmSmmu4K.h',folder/'ArmSmmu4K.h')
        states=set()
        assert set(EXPECTED)=={'Ace6tA829Buffers.h','Ace6tA829PageTable.h','PlrA829.cpp'}
        for name,sha in EXPECTED.items():
            original=reference(name)
            assert hashlib.sha256(original.encode()).hexdigest() == sha
            modified=adapt(name,original)
            assert modified!=original
            try:
                adapt(name,modified)
            except (ValueError, AssertionError):
                pass
            else:
                raise AssertionError('double adaptation accepted')
            if local:
                live=(src/name).read_text()
                assert live in (original,modified)
                states.add(live==modified)
            (base/name).write_text(original)
            (trial/name).write_text(modified)
        env=dict(os.environ,TMPDIR=d,CLANG_MODULE_CACHE_PATH=d+'/cache')
        host(base,trial,env)
        if local:
            assert len(states)==1, 'mixed stage'
            assert not args.verify_stage or states=={True}, 'not yet adapted'
            print('PASS complete stage', 'adapted' if states=={True} else 'pre-adaptation')
            results=arm64e(build,base,trial,env)
            assert results['PlrA829UserClient.cpp']['checked_slots']>0
            print('PASS unchanged UserClient slots',results['PlrA829UserClient.cpp']['checked_slots'])


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('requires assertions')
    main()
