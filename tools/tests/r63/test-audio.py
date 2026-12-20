#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""R63 host-only audio. Never opens devices, runs firmware, or starts the DSP."""
from pathlib import Path
import os
import subprocess as sp
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
D = ROOT/'port-full74/device'
BOARD = ROOT/'work/board/pinned/UniXNU-ace6t-ios27/board/package'
CACHE = ROOT/'work/plr110-fw-cache/tfa'
if not __debug__:
    sys.exit('requires assertions')


def run(*args):
    sp.run(args, check=True)


with tempfile.TemporaryDirectory() as folder:
    tmp = Path(folder)
    stage = tmp/'stage'
    os.environ.update(PLR_PROJECT_ROOT=str(ROOT), TMPDIR=str(tmp), CLANG_MODULE_CACHE_PATH=str(tmp/'cache'))
    sp.run([sys.executable, '-B', D/'scripts/plr_peripherals.py', '--stage-only', stage, '--ace', BOARD],
           stdout=sp.DEVNULL,check=True)
    run(sys.executable, '-B', BOARD.parent/'scripts/export-ace6t-tfa-profile.py', CACHE/'tfa98xx.cnt', tmp/'profile.bin', '--binary')
    (tmp/'mach').mkdir()
    (tmp/'mach/vm_param.h').write_text('typedef int boolean_t; typedef unsigned ppnum_t;\n#define PAGE_SHIFT 14\n')
    flags = ['-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
             '-fno-sanitize-recover=all','-I',stage,'-I',BOARD,'-I',tmp]
    for src,obj in [(stage/'QcomGlink.c','glink.o'),(BOARD/'Adsp/ShengGpr.c','gpr.o')]:
        run('xcrun','clang','-std=c11',*flags,'-c',src,'-o',tmp/obj)
    run('xcrun','clang++','-std=c++17',*flags,HERE/'test-audio.cpp',tmp/'glink.o',tmp/'gpr.o','-o',tmp/'test')
    run(tmp/'test',CACHE,tmp/'profile.bin')
