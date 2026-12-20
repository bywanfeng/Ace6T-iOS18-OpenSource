#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the actual added C in plr-sb-trap.patch with synthetic host states."""
import os
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
patch = here.parents[2]/'port-full74/device/patches/xnu/plr-sb-trap.patch'
added = '\n'.join(line[1:] for line in patch.read_text().splitlines()
                  if line.startswith('+') and not line.startswith('+++'))
start = added.index('static uintptr_t\nplr_sb_user_pc(')
hook = added.index('\tif (sig == SIGTRAP', start)
with tempfile.TemporaryDirectory(prefix='plr-trap-') as tmp:
    out = Path(tmp)
    (out/'implementation.inc').write_text(added[start:hook])
    (out/'dispatch.inc').write_text(added[hook:]+'\n')
    subprocess.run([os.environ.get('CC', 'clang'), '-std=c11', '-O1',
                    '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', '-I', str(out),
                    str(here/'test-trap.c'), '-o', str(out/'test')], check=True)
    subprocess.run([str(out/'test')], check=True)
