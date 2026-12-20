#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Feed six verified immutable OTA files into the concurrent GLINK owner test."""
from pathlib import Path
import runpy
import subprocess

root=Path(__file__).resolve().parents[3]
data,info=runpy.run_path(str(root/'tools/check-plr-tftp.py'))['c11'](root,True)
if len(data)!=22362239 or not info:
    raise ValueError('unexpected catalog')
subprocess.run(['bash',root/'tools/tests/r59/test-owner.sh',
                root/'work/r58-scratch/bridge/sources/pong','--catalog'],input=data,
               check=True,cwd=root,timeout=90)
