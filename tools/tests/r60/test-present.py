#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Host regression. --local compiles four 22G100 objects and checks HID and display slot bindings."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess as sp
import tempfile
import runpy

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
PKG = ROOT/'port-full74/device/package'


def scale_symbol(obj, defined):
    magic, cpu, subtype, kind, count = struct.unpack_from('<5I', obj)
    assert (magic, cpu, subtype, kind) == (0xfeedfacf, 0x100000c, 0xc0000002, 1)
    pos = 32
    for _ in range(count):
        cmd, size = struct.unpack_from('<II', obj, pos)
        if cmd == 2:
            syms, n, names, _ = struct.unpack_from('<4I', obj, pos + 8)
            for i in range(n):
                index, typ = struct.unpack_from('<IB', obj, syms + 16*i)
                if typ & 0xe0 or not typ & 1 or bool(typ & 0xe) != defined:
                    continue
                name = obj[names+index:obj.index(b'\0', names+index)]
                if b'plr_gpu_scale' in name and b'PresentTiming' in name:
                    return name
        pos += size
    raise AssertionError('no matching scale symbol')


def stage_legacy(build, temp):
    original = build.parents[1]/'drivers/GopFramebuffer/NativeLegacyDisplay.cpp'
    staged = sp.check_output(['patch','-s','-o','-','-i',PKG/'PlrGop22G100.patch',original],cwd=temp)
    assert hashlib.sha256(staged).hexdigest() == '69822be73aadcdb549747ec982de985fa022d4c02e02edb77ccba42b384ff6f2'
    adapter = (PKG.parent/'scripts/plr_legacy.py').read_text()
    scope = {}
    exec(adapter[adapter.index('def instrument_swipes'):adapter.index('def prepare_legacy')],scope)
    net = scope['instrument_swipes'](staged.decode())
    assert ("assert sha(src)=='" + hashlib.sha256(net.encode()).hexdigest() + "'") in adapter
    assert net.count('if(swipeValidated)plr_swipe_retired(') == 1
    assert net.index('if(!retireSwap(request,force,confirmedTime))return;') < net.index('if(swipeValidated)plr_swipe_retired(')
    assert net.index('submitLegacyBlank(') < net.index('swipeValidated=validatedMachAt(') < net.index('submitLegacyCpu(')
    (temp/original.name).write_text(net)


def check_swipe(objects, temp):
    methods = runpy.run_path(str(ROOT/'scripts/macho_methods.py'))
    def symbols(name, defined):
        syms = methods['symtab'](objects[name])[0]
        return {s for s,t,_,_ in syms if t&1 and bool(t&14)==defined}
    exports = symbols('PlrDisplay.cpp', True)
    assert {'_plr_swipe_token', '_plr_swipe_retired', '_plr_last_hid', '_plr_hid_accepted',
            '_plr_swipe_poll'} <= exports
    assert {'_plr_swipe_token', '_plr_swipe_retired'} <= symbols('NativeLegacyDisplay.cpp', False)
    assert {'_plr_ui_activity', '_plr_hid_accepted'} <= symbols('PlrTouchDevice.cpp', False)
    for name, table, fixture, count in (
            ('PlrTouchDevice.cpp', '__ZTV14PlrTouchDevice', 'hid-device', 207),
            ('PlrTouchDevice.cpp', '__ZTV15PlrButtonDevice', 'hid-device', 207),
            ('NativeLegacyDisplay.cpp', '__ZTV19NativeLegacyDisplay', 'legacy-display', 368)):
        obj = temp/'check.o'
        obj.write_bytes(objects[name])
        slots = json.loads((ROOT/'work/island'/f'{fixture}-22G100-d74ap.json').read_bytes())['slots']
        funcs = methods['dispatch'](obj, table)
        assert len(slots)==len(funcs)==count
        for (symbol,attr),(_,div) in zip(funcs,slots):
            assert attr==(1,0,int(div,16),1) and 'pure_virtual' not in symbol
    marker = objects['PlrDisplay.cpp'].split(b'PLR swipe v1 ',1)[1].split(b'\0',1)[0]
    assert marker == (b'n=%u f=%u hid=%u phase=%u hid_us=%llu valid_us=%llu start_us=%llu '
                      b'post_us=%llu retire_us=%llu mode=%u\n')
    worst = b'PLR swipe v1 ' + marker.replace(b'%llu',b'%u') % (*([2**32-1]*3),3,*([2**64-1]*5),3)
    assert len(worst) == 217
    privacy = runpy.run_path(str(ROOT/'work/full74/plrlogprivacy.py'))['ui_metric']
    u,t=2**32-1,2**64-1
    for prefix, args in ((b'PLR gap v1 ',(u,u,3,3,t,t,t,t)),
                         (b'PLR gapstat v1 ',(u,2,u,0,0,0,0,0,0,0,u,t))):
        fmt = objects['PlrDisplay.cpp'].split(prefix,1)[1].split(b'\0',1)[0]
        record = prefix + fmt.replace(b'%llu',b'%u') % args
        assert len(record)<=255 and record.endswith(b'\n') and privacy(record[:-1])
    print('PASS swipe format, HID/retire symbol edges, 207/207/368 real vtable slot discriminators')


def kernel(env):
    build = Path(json.loads((ROOT/'port-full74/resolved.json').read_bytes())['output'])/'tree/build/plr-touch'
    recipe = json.loads((build/'build.json').read_bytes())
    objects = {}
    temp = Path(env['TMPDIR'])
    stage_legacy(build,temp)
    clang = sp.check_output(['xcrun', '--find', 'clang'], text=True).strip()
    for record in recipe['records']:
        name = Path(record['source']).name
        if name not in ('PlrDisplay.cpp', 'PlrA829.cpp', 'PlrTouchDevice.cpp', 'NativeLegacyDisplay.cpp'):
            continue
        args = record['args'].copy()
        assert '--target=arm64e-apple-ios18.6.0' in args and args.count('-o') == 1
        assert not any(s.startswith(('-M', '@', '-load', '-plugin', '-save-temps')) for s in args)
        args[0] = clang
        args[args.index('-o')+1] = '-'
        args[args.index(record['source'])] = str((temp if name == 'NativeLegacyDisplay.cpp' else PKG)/name)
        args.extend(['-iquote', str(PKG), '-iquote', str(build/'plr-a829'), '-Werror', '-Wno-error=deprecated-anon-enum-enum-conversion'])
        c = sp.run(args, cwd=Path(record['recipe']).parent, env=env, capture_output=True)
        if c.returncode:
            raise RuntimeError(c.stderr.decode(errors='replace'))
        objects[name] = c.stdout
    show, gpu = objects['PlrDisplay.cpp'], objects['PlrA829.cpp']
    assert scale_symbol(show, False) == scale_symbol(gpu, True)
    assert b'PLR copy F%u ' in show and b'PLR A829 frame=%u completed' in gpu
    marker = show.split(b'PLR present v1 ', 1)[1].split(b'\0', 1)[0]
    fields = b'n result path gap_us prepare_us import_us build_us submit_us release_us check_us store_us finish_us total_us checked'
    assert marker == b' '.join(k+b'=%u' for k in fields.split()) + b'\n'
    limit = 2**32 - 1
    worst = b'PLR present v1 ' + marker % (limit, limit, 9, limit, *([99999999]*8), limit, 1)
    assert len(worst) <= 255
    print('PASS arm64e objects in memory, matching scale symbol and bounded presentation fields')
    check_swipe(objects,temp)


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('requires Python assertions')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--local', action='store_true')
    local = parser.parse_args().local
    scratch = ROOT/'work/r60-scratch/session'
    scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=scratch) as temp:
        env = dict(os.environ, TMPDIR=temp, CLANG_MODULE_CACHE_PATH=temp+'/cache')
        opts = ['-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror', '-I', PKG,
                '-fsanitize=address,undefined', '-fno-sanitize-recover=all']
        if local:
            opts.extend(['-DPLR_TEST_PANEL', '-I', ROOT/'work/board/pinned/UniXNU-ace6t-ios27/board/package'])
        exe = Path(temp)/'present'
        sp.run(['clang++', *opts, HERE/'test-present.cpp', '-o', exe], cwd=temp, env=env, check=True)
        sp.run([exe], cwd=temp, env=env, check=True)
        if local:
            kernel(env)
