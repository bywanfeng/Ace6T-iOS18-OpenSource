#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline playback test against the board's real HAL mixer, GPR, GLINK and C11 data."""
from pathlib import Path
import os
import subprocess as sp
import sys
import tempfile

if not __debug__:
    sys.exit("assertions required")
here = Path(__file__).resolve().parent
root = here.parents[2]
d = root/'port-full74/device'
board = root/'work/board/pinned/UniXNU-ace6t-ios27/board/package'
cache = root/'work/plr110-fw-cache/tfa'
sys.path.insert(0, str(d/'scripts'))
sys.dont_write_bytecode = True
from plr_acdb import files
from plr_audio import adapt_service


def run(*args):
    sp.run(args, check=True)


assert len(files(cache)) == 5
with tempfile.TemporaryDirectory(prefix='plr-play-') as temp:
    t = Path(temp)
    os.environ.update(TMPDIR=temp, CLANG_MODULE_CACHE_PATH=str(t/'cache'))
    run(sys.executable, '-B', board.parent/'scripts/export-ace6t-tfa-profile.py',
        cache/'tfa98xx.cnt', t/'profile.bin', '--binary')
    hal = (board.parent/'hal/Ace6tAudioPlugIn.c').read_text()
    (t/'mix.inc').write_text(hal[hal.index('static inline int16_t toS16('):hal.index('static OSStatus EndIOOperation(')])
    s = adapt_service((board/'Ace6tAudioService.cpp').read_text())
    start = s.index('IOReturn request(')
    (t/'service.inc').write_text(s[start:s.index('\n}\n}',start)+2]+'\n'+s[s.index('extern "C" bool plr_audio_stage_period'):])
    flags = ['-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all',
             '-I',d/'package','-I',board,'-I',t]
    objects = []
    for source in (board/'Adsp/ShengGpr.c',board/'Adsp/QcomGlink.c',here.parent/'r62/test-audio-hal.c'):
        obj = t/(source.stem+'.o')
        run('xcrun','clang','-std=c11',*flags,'-c',source,'-o',obj)
        objects.append(obj)
    run('xcrun','clang++','-std=c++17',*flags,'-fno-exceptions','-fno-rtti',here/'test-play.cpp',*objects,'-o',t/'test')
    run(t/'test',cache,t/'profile.bin')
