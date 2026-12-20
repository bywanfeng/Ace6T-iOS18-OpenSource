#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Run actual PLR UI sampler code against synthetic workers and Mach receives.

With --objects, also compile private copies of all three XNU translation units
with local arm64e DEVELOPMENT object recipes. No boot or device access.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
EXEC = 'bsd/kern/kern_exec.c'
SCHED = 'osfmk/kern/thread.c'
MSG = 'osfmk/ipc/mach_msg.c'


def hunks(patch, path):
    active = False
    hunk = []
    for line in patch.read_text().splitlines(keepends=True):
        if line.startswith(('--- ', '@@ ')):
            if hunk:
                yield hunk
            hunk = []
            if line.startswith('--- '):
                active = line.strip().split()[-1] == 'a/' + path
        elif active and not line.startswith('+++ '):
            hunk.append(line)
    if hunk:
        yield hunk


def extract(lag, ipc, scratch):
    def additions(h):
        return ''.join(l[1:] for l in h if l.startswith('+'))
    body = additions(next(hunks(lag, EXEC)))
    for hunk in hunks(ipc, EXEC):
        before = ''.join(l[1:] for l in hunk if l[0] in ' -')
        after = ''.join(l[1:] for l in hunk if l[0] in ' +')
        assert body.count(before) == 1, 'unexpected IPC overlay context'
        body = body.replace(before, after)
    body = body.replace('#include <kern/clock.h>', '').replace('#include <kern/thread_call.h>', '')
    assert 'plr_ui_ipc_fetch(slot, tid' in body
    source = additions(next(hunks(lag, SCHED))) + additions(next(hunks(ipc, MSG))) + body
    assert all(s not in source for s in ('thread_suspend(', 'copyin(', 'ipc_port_translate',
                                        'thread_info_internal(', 'thread_abort(', 'wait_event'))
    assert ipc.read_text().count('plr_ui_ipc_end(true, mr);') == 1
    assert ipc.read_text().count('plr_ui_ipc_end(false, mr);') == 1
    (scratch/'sampler.inc').write_text(source)


def objects(lag, ipc, tree, scratch):
    build = tree/'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837'
    recipes = {}
    for rel in (EXEC, SCHED, MSG):
        path = build/rel.split('/')[0]/'DEVELOPMENT'/(Path(rel).stem + '.o.json')
        r = json.loads(path.read_text().strip().rstrip(','))
        assert Path(r['file']).resolve() == (tree/'.cache/xnu-work'/rel).resolve()
        recipes[rel] = r
        target = scratch/rel
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(Path(r['file']).read_bytes())
    for p, markers in ((lag, {EXEC: 'plr_ui_activity(void)', SCHED: 'plr_ui_sched(thread_t'}),
                       (ipc, {EXEC: 'plr_ui_ipc_fetch(unsigned', MSG: 'plr_ui_ipc_begin('})):
        present = [needle in (scratch/f).read_text() for f, needle in markers.items()]
        if any(present):
            assert all(present), f'inconsistent staging for {p.name}'
            continue
        subprocess.run(['patch', '-p1', '-F', '0', '-i', str(p.resolve())], cwd=scratch,
                       stdin=subprocess.DEVNULL, check=True)
    for rel, r in recipes.items():
        args = list(r['arguments'])
        dest = scratch/Path(rel).with_suffix('.o')
        assert args[2] == r['file'] and args[3] == '-o' and args.count('-o') == 1
        assert not {'-MJ', '-MF', '-MD', '-MMD'}.intersection(args)
        args[2], args[4] = str(scratch/rel), str(dest)
        args += ['-iquote', str(Path(r['file']).parent)]
        proc = subprocess.run(args, cwd=r['directory'], capture_output=True)
        if proc.returncode:
            print(proc.stderr.decode(errors='replace'))
            proc.check_returncode()
        symbol = {EXEC: '_plr_ui_activity', SCHED: '_plr_ui_sched', MSG: '_plr_ui_ipc_take'}[rel]
        exported = subprocess.check_output(['nm', '-gU', str(dest)], text=True)
        assert any(line.endswith(' T ' + symbol) for line in exported.splitlines()), symbol
        print('PASS R60 local XNU', dest.name, dest.stat().st_size, hashlib.sha256(dest.read_bytes()).hexdigest())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--objects', action='store_true')
    parser.add_argument('--tree', type=Path, default=ROOT/'port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree')
    parser.add_argument('--patch-dir', type=Path, default=ROOT/'port-full74/device/patches/xnu')
    options = parser.parse_args()
    lag = options.patch_dir/'plr-ui-lag.patch'
    ipc = options.patch_dir/'plr-ui-ipc.patch'
    with tempfile.TemporaryDirectory(prefix='plr-ui-lag-') as tmp:
        out = Path(tmp).resolve()
        extract(lag, ipc, out)
        subprocess.run([os.environ.get('CC', 'clang'), '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-O1',
                        '-I', str(out), str(HERE/'test-ui-lag.c'), '-o', str(out/'test')], check=True)
        subprocess.run([str(out/'test')], check=True)
        if options.objects:
            objects(lag, ipc, options.tree.resolve(), out)


if __name__ == '__main__':
    main()
