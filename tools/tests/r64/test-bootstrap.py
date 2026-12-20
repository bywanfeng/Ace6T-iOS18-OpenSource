#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the PLR registrar's apply recovery without touching system preferences."""
import argparse
import os
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
cli = argparse.ArgumentParser(description=__doc__)
cli.add_argument('--local', action='store_true', help='compile the expanded pinned registrar too')
cli.add_argument('--root', type=Path, default=ROOT, help='repository root for a scratch review')
args = cli.parse_args()
if not __debug__:
    sys.exit('assertions required')
root = args.root.resolve()
dev = root/'port-full74/device'
pkg = HERE if (HERE/'PlrStationService.h').is_file() else dev/'package'
scripts = HERE if (HERE/'plr_station.py').is_file() else dev/'scripts'
adapter = runpy.run_path(str(scripts/'plr_station.py'))
with tempfile.TemporaryDirectory(prefix='plr-bootstrap-') as tmp:
    folder = Path(tmp)
    env = dict(os.environ, TMPDIR=tmp, CLANG_MODULE_CACHE_PATH=str(folder/'cache'))
    if args.local:
        raw = root/'work/board/pinned/UniXNU-ace6t-ios27/board/package/Ace6tWifiConfig.c'
        source = adapter['adapt_registration'](raw.read_bytes())
        assert source.count('plr_remember_apply(') == source.count('plr_finish_apply(') == 1
        (folder/'registration.inc').write_text(source)
    subprocess.run(['xcrun','clang','-std=gnu11','-Wall','-Wextra','-Werror','-O1',
                    '-Wno-unused-function','-I',folder,'-I',pkg,
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all',
                    *(['-DPLR_LOCAL'] if args.local else []), HERE/'test-bootstrap.c',
                    '-framework','CoreFoundation','-o',folder/'test'], env=env,cwd=folder,check=True)
    subprocess.run([folder/'test'], cwd=folder,env=env,check=True,timeout=20)
