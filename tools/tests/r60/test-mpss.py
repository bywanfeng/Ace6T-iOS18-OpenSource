#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Portable schedule regression. --local also exercises the staged PMIC worker."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
DEVICE = ROOT / 'port-full74/device'
OUT = ROOT / 'work/r60-scratch/mpss'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--local', action='store_true', help='needs local pinned Ace6T and Pong sources')
    args = parser.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=OUT) as temp:
        d = Path(temp)
        env = dict(os.environ, TMPDIR=temp, CLANG_MODULE_CACHE_PATH=str(d/'cache'),
                   PLR_PROJECT_ROOT=str(ROOT), PLR_MPSS_CLIENT='1')

        def run(*cmd):
            subprocess.run(cmd, env=env, cwd=d, check=True, timeout=60)

        def test(name, *extra):
            run(os.environ.get('CXX', 'clang++'), '-std=c++17', '-O1', '-Wall', '-Wextra',
                '-Werror', '-fno-rtti', '-fno-exceptions', '-fsanitize=address,undefined',
                '-fno-sanitize-recover=all', *extra, '-I', DEVICE/'package',
                HERE/f'test-mpss-{name}.cpp', '-o', d/name)
            run(d/name)

        test('schedule')
        if not args.local:
            return
        stage = d/'staged'
        ace = ROOT/'work/board/pinned/UniXNU-ace6t-ios27/board/package'
        subprocess.run([sys.executable, '-B', DEVICE/'scripts/plr_peripherals.py',
                        '--stage-only', stage, '--ace', ace], env=env, cwd=d,
                       stdout=subprocess.DEVNULL, check=True, timeout=60)
        # Keep the exact loop, PMIC callbacks, observer and runtime. Exclude
        # kernel headers, hardware bus methods and unrelated ARM cache assembly.
        worker = (stage/'Ace6tPmicPower.cpp').read_text()
        observer = (stage/'PlrPmicSmemBus.h').read_text()
        runtime = (stage/'PlrModemRuntime.cpp').read_text()
        (d/'worker.inc').write_text(worker[worker.index('namespace {'):
                                           worker.index('Ace6tPmicPowerState ace6t_pmic_power_state')])
        (d/'observer.inc').write_text(observer[observer.index('    unsigned observeMpss('):
                                                observer.index('    int open(uint16_t remoteHost)')])
        (d/'runtime.inc').write_text(runtime[runtime.index('namespace {'):])
        test('worker', '-pthread', '-I', d, '-I', stage, '-I', ace)


if __name__ == '__main__':
    main()
