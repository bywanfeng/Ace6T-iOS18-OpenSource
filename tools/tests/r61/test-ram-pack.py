#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Real driver, RAM-only synthetic page patterns, no filesystem mounting."""
from pathlib import Path
import argparse, hashlib, os, subprocess as sp, tempfile

if not __debug__:
    raise SystemExit("assertions required")
here=Path(__file__).resolve().parent
root=here.parents[2]
vendor=root/'work/board/ramroot/host/vendor'
ap=argparse.ArgumentParser(description=__doc__)
ap.add_argument('--previous',type=Path,help='R60 source/volatile directory to run instead of current tree')
ap.add_argument('--tsan',action='store_true')
ap.add_argument('--capacity',action='store_true')
args=ap.parse_args()
source=args.previous.resolve() if args.previous else root/'work/island/driver'
if args.previous:
    assert hashlib.sha256((source/'PlrVolatileCore.hpp').read_bytes()).hexdigest()=='01e207520d21331cbd60d50bd8453d7f3fcf0a3e886dad6424acddaa87bed95a'
fixture=(here.parent/'r60/test-ramdisk.cpp').read_text()
assert fixture.count('constexpr size_t bad[]=')==1
with tempfile.TemporaryDirectory() as d:
    temp=Path(d)
    (temp/'RamFixture.inc').write_text(fixture[:fixture.index('constexpr size_t bad[]=')]+'}\n')
    env=dict(os.environ,TMPDIR=d,CLANG_MODULE_CACHE_PATH=d+'/cache',TSAN_OPTIONS='halt_on_error=1')
    flags=['-fsanitize=thread'] if args.tsan else ['-fsanitize=address,undefined','-fno-sanitize-recover=all']
    sp.run(['xcrun','clang++','-std=c++17','-O2','-g0','-Wall','-Wextra','-Werror',
            '-I',vendor/'VerifiedRoot','-I',vendor/'RamBlock','-I',temp,'-I',source,*flags,
            f'-DPRIOR={int(bool(args.previous))}',here/'test-ram-pack.cpp','-o',temp/'test'],
           check=True,cwd=d,env=env)
    sp.run([temp/'test',root/'packages/d74ap/data/data.dbr',str(int(args.capacity))],
           env=env,cwd=d,check=True,timeout=150)
