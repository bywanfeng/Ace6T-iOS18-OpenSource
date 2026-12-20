#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the exact DHCP RAM parent patch in memory, without host VFS actions.

--objects applies the patch to a temporary copy of the existing XNU source
and compiles just that copy with the matching iOS arm64e recipe.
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
PATCH = ROOT/'port-full74/device/patches/xnu/plr-dhcp-parent.patch'
REL = Path('bsd/kern/kern_exec.c')
TREE = ROOT/'port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree'


def extract(folder):
    assert (PATCH.parent/'series').read_text().splitlines().count(PATCH.name) == 1
    head, body, gate = PATCH.read_text().split('\n@@ ')
    assert head.splitlines() == ['--- a/'+str(REL), '+++ b/'+str(REL)]
    assert not any(line.startswith('-') for h in (body,gate) for line in h.splitlines()[1:])
    def inserted(hunk):
        return ''.join(x[1:] for x in hunk.splitlines(keepends=True) if x.startswith('+'))
    # The first added brace closes the previous function. The final brace
    # shared with the old context now closes plr_seed_dhcp_parent instead.
    code = inserted(body)
    assert code.startswith('}\n\n/* ') and body.endswith(
        ' }\n \n /* Both files are new preferences on the verified RAM volume only.')
    code = code[3:]+'}\n'
    guard = inserted(gate)
    assert 'same_build == 1)' in gate
    assert gate.index('plr_seed_same_build(p, dev[2], false)') < gate.index('plr_seed_dhcp_parent')
    assert code.count('vn_create(') == code.count('vn_authorize_mkdir(') == 1
    assert all(word not in code+guard for word in (
        'vnode_setattr(', 'vnode_open(', 'vn_open(', 'vnode_remove(',
        'vnode_rename(', 'kauth_cred_set', 'VNODE_LOOKUP_NOAUTH', '"/dev/', '"leases"'))
    (folder/'parent.inc').write_text(code)
    (folder/'gate.inc').write_text(guard)
    return code, guard


def object_test(tree, folder, code, guard):
    recipe = tree/'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/bsd/DEVELOPMENT/kern_exec.o.json'
    item = json.loads(recipe.read_text().strip().rstrip(','))
    src = Path(item['file'])
    assert src.resolve() == (tree/'.cache/xnu-work'/REL).resolve()
    target = folder/REL
    target.parent.mkdir(parents=True)
    target.write_bytes(src.read_bytes())
    if 'plr_seed_dhcp_parent(' not in target.read_text():
        cmd = ['patch', '-p1', '-F', '0', '-i', str(PATCH)]
        for suffix in (['--dry-run'], []):
            subprocess.run(cmd+suffix, cwd=folder, stdin=subprocess.DEVNULL, check=True)
    for expected in (code, guard):
        assert target.read_text().count(expected) == 1, 'stale or incomplete patch in source'
    args = item['arguments'][:]
    assert args[2] == item['file'] and args[3:5] == ['-o','kern_exec.o'] and args.count('-o') == 1
    assert not {'-MD', '-MMD', '-MJ', '-MF', '-save-temps', '-serialize-diagnostics'}.intersection(args)
    assert any(x.startswith('--target=arm64e-apple-ios18.6') for x in args)
    output = folder/'kern_exec.o'
    args[2], args[4] = str(target), str(output)
    args.extend(['-iquote', str(src.parent)])
    proc = subprocess.run(args, cwd=item['directory'], capture_output=True)
    if proc.returncode:
        print(proc.stderr.decode(errors='replace'))
        proc.check_returncode()
    obj = output.read_bytes()
    assert b'PLR dhcpparent v1 stage=%u rc=%d' in obj
    print('PASS R60 XNU arm64e kern_exec.o',len(obj),hashlib.sha256(obj).hexdigest())


def main():
    if not __debug__:
        raise SystemExit('Tests require Python assertions')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--objects', action='store_true')
    parser.add_argument('--tree', type=Path, default=TREE)
    opts = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='plr-dhcp-parent-') as temp:
        folder = Path(temp).resolve()
        code, guard = extract(folder)
        subprocess.run([os.environ.get('CC', 'clang'), '-std=c11', '-O1', '-g0', '-Wall',
                        '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', '-I', folder, HERE/'test-dhcp-parent.c',
                        '-o', folder/'test'], check=True)
        subprocess.run([folder/'test'], check=True)
        if opts.objects:
            object_test(opts.tree.resolve(), folder, code, guard)


if __name__ == '__main__':
    main()
