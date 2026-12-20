#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Local host replay of display OOM recovery against the staged graphics code."""
from pathlib import Path
import argparse
import hashlib
import os
import runpy
import shutil
import subprocess as sp
import tempfile

if not __debug__:
    raise SystemExit("assertions required")
here=Path(__file__).resolve().parent
leaf=runpy.run_path(str(here.parent/'r60/test-leaf-clean.py'))
pin, pkg=leaf['PIN'],leaf['PKG']
ap=argparse.ArgumentParser(description=__doc__)
ap.add_argument('--previous',type=Path,help='optional R60 source/A829 directory')
args=ap.parse_args()
previous={
    'Ace6tA829Buffers.h':'53a096fdffa93f5d8dbd3d92cb17cccf4ff4a41ef8dc46f39f12dd7a104a798f',
    'Ace6tA829PageTable.h':'6e187ecefab777a9ba24fb02e711d032c5ad38011bd43d1c95487b6e0743fcd4'
}
fixture=(here.parent/'r60/test-leaf-clean.cpp').read_text()
assert fixture.count('int main() {')==1
for prior in ([True,False] if args.previous else [False]):
    with tempfile.TemporaryDirectory() as tmp:
        p=Path(tmp)
        shutil.copyfile(pin/'ArmSmmu4K/ArmSmmu4K.h',p/'ArmSmmu4K.h')
        for name,digest in previous.items():
            if prior:
                data=(args.previous/name).read_bytes()
                assert hashlib.sha256(data).hexdigest()==digest
            else:
                data=leaf['adapt'](name,leaf['reference'](name)).encode()
                assert (hashlib.sha256(data).hexdigest()!=digest)==(name=='Ace6tA829Buffers.h')
            (p/name).write_bytes(data)
        (p/'DisplayFixture.inc').write_text(fixture.replace('int main() {','static void referencePixels() {'))
        leaf['hostshim'](p)
        env=dict(os.environ, TMPDIR=tmp, CLANG_MODULE_CACHE_PATH=tmp+'/cache')
        sp.run(['xcrun','clang++','-std=c++17','-O2','-Wall','-Wextra','-Werror',
                '-Wno-unused-parameter','-fsanitize=address,undefined','-fno-sanitize-recover=all',
                '-DCANDIDATE=1',f'-DPRIOR={int(prior)}','-I',p,'-I',pkg,
                '-I',pin/'UniXNU-ace6t-ios27/board/package',here/'test-display-retry.cpp','-o',p/'retry'],
               cwd=tmp,check=True,env=env)
        run=sp.check_output([p/'retry'],cwd=tmp,env=env,text=True).splitlines()
        assert len(run)==7 and run[-1].startswith('PASS 20 retry cases')
        print('R60' if prior else 'R61',run[-1], flush=True)
