#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the PLR110 read-only owner over paired RAM GLINK rings, without a device."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
DEVICE = ROOT/'port-full74/device'
R59 = HERE.parent/'r59'
R58 = HERE.parent/'r58'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--pong', type=Path, default=ROOT/'work/r58-scratch/bridge/sources/pong',
                        help='Local pinned Pong QRTR source directory')
    parser.add_argument('--legacy', action='store_true', help='Also run the R58 and R59 suites')
    args = parser.parse_args()
    flags = ['-O1', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
             '-fno-sanitize-recover=all']
    cc = [os.environ.get('CC', 'clang'), '-std=c11', *flags]
    cxx = [os.environ.get('CXX', 'clang++'), '-std=c++17', '-fno-rtti', '-fno-exceptions', *flags]
    with tempfile.TemporaryDirectory(prefix='plr-owner-') as tmp:
        out = Path(tmp).resolve()

        def run(*cmd):
            env = dict(os.environ, TMPDIR=str(out), CLANG_MODULE_CACHE_PATH=str(out/'cache'))
            subprocess.run(cmd, cwd=out, env=env, check=True, stdin=subprocess.DEVNULL)

        for source, header in [('owner', 'owner-peer.hpp'), ('pong-link', 'pong-peer.hpp')]:
            # Keep the R59 helper verbatim. Neither historical suite needs test
            # conditionals or a renamed main with different return semantics.
            fixture = (R59/f'test-{source}.cpp').read_text()
            if fixture.count('\nint main(') != 1:
                raise ValueError(f'unexpected {source} fixture')
            (out/header).write_text(fixture.split('\nint main(')[0]+'\n')
        # Bind a synthetic RAM-only server without requiring the unrelated
        # OEM file catalogue. The production Owner implementation is intact.
        fixture = (out/'owner-peer.hpp').read_text()
        for before, after in [('files.empty()?nullptr:&server', 'server.ready()?&server:nullptr'),
                              ('if (!files.empty()) checkFiles();',
                               'if (!files.empty()) checkFiles(); else if (server.ready()) take(4);')]:
            if fixture.count(before) != 1:
                raise ValueError('unexpected RMTFS fixture anchor')
            fixture = fixture.replace(before, after)
        (out/'rmtfs-owner-peer.hpp').write_text(fixture)
        for script, extra in [('plr_mpss_link.py', []),
                              ('plr_mpss_pong.py', ['--source', args.pong.resolve()])]:
            run(sys.executable, '-B', DEVICE/'scripts'/script, '--stage', out, *extra)
        run(*cc, '-c', out/'PlrMpssGlink.c', '-o', out/'glink.o')
        run(*cxx, '-c', out/'PongModemQrtr.cpp', '-o', out/'pong.o')
        tests = [HERE/'test-owner.cpp', HERE/'test-owner-flow.cpp', HERE/'test-rmtfs-owner.cpp']
        if args.legacy:
            tests += [R58/'test-mpss.cpp', R58/'test-link.cpp', R58/'test-qmux.cpp',
                      R59/'test-owner.cpp', R59/'test-pong-link.cpp']
        for test in tests:
            run(*cxx, '-I', DEVICE/'package', '-I', R58, '-I', out, test,
                out/'glink.o', out/'pong.o', '-o', out/'test')
            run(out/'test')


if __name__ == '__main__':
    main()
