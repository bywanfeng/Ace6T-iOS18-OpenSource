#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Local-only R59 C11 delivery rehearsal. Never touches device or boot payloads."""
from hashlib import sha256
import argparse
import json
import os
from pathlib import Path
import runpy
import subprocess
import tempfile

from plr_c11_memory import BUNDLE_BYTES, BUNDLE_HASH, check

ROOT=Path(__file__).resolve().parents[1]
PIN='c5636725110081f3ebf4c1c24e5f24c22206b2a72583cc672335709fcd6df3b1'
MCFG='59afde971458b33227bda9d4e5a1f03e5f77e69f2faed36b1326da7128f39a03'
OEM='af36342ddec314e091f5040e1d432dc2cff5d313ec5b4e6985db641c2d773a0c'
TOTAL, SPLIT, BLOCK=22362239, 309991, 1<<20
DIR=ROOT/'work/r59-scratch/firmware'/PIN[:16]
BASE=runpy.run_path(str(ROOT/'tools/stage-plr-mpss.py'))


def manifest(payload):
    v=memoryview(payload)
    check(len(v)==TOTAL and sha256(v).hexdigest()==PIN and
          sha256(v[:SPLIT]).hexdigest()==MCFG and sha256(v[SPLIT:]).hexdigest()==OEM,
          'wrong catalog or swapped OEM data')
    return dict(format='PLR59 files', boot=False, paired_bundle=BUNDLE_HASH, digest=PIN,
                bytes=TOTAL, split=SPLIT, block_bytes=BLOCK,
                blocks=[sha256(v[i:i+BLOCK]).hexdigest() for i in range(0,TOTAL,BLOCK)])


def receive(chunks, meta):
    """Publish only a complete, pinned, immutable catalog after a fresh reassembly."""
    buf=bytearray()
    for offset, data in chunks:
        check(len(buf)==offset<TOTAL and not offset%BLOCK and
              len(data)==min(BLOCK,TOTAL-offset) and
              sha256(data).hexdigest()==meta['blocks'][offset//BLOCK], 'block rejected')
        buf.extend(data)
    check(manifest(buf)==meta, 'incomplete or wrong metadata')
    return bytes(buf)


def replay(folder, owner):
    catalog, plan=folder/'files.bin',folder/'blocks.json'
    check(not folder.is_symlink() and all(p.is_file() and not p.is_symlink() and p.stat().st_nlink==1
                                         for p in (catalog,plan)) and catalog.stat().st_size==TOTAL
          and plan.stat().st_size<=4096,'unexpected files')
    data, meta=catalog.read_bytes(), json.loads(plan.read_bytes())
    check(manifest(data)==meta, 'unexpected catalog metadata')
    blocks=[(i,memoryview(data)[i:i+BLOCK]) for i in range(0,TOTAL,BLOCK)]
    for wrong in (blocks[1:],blocks[:-1],[blocks[0],*blocks],blocks+[(TOTAL,b'')],
                  [(0,bytes(BLOCK))],[(0,data[:BLOCK-1])],[(1,data[:BLOCK])]):
        try:
            receive(wrong,meta)
        except ValueError:
            continue
        raise ValueError('incomplete or incorrect file was published')
    payload=receive(blocks,meta)
    if owner:
        result=subprocess.run(['bash',ROOT/'tools/tests/r59/test-owner.sh',
                               ROOT/'work/r58-scratch/bridge/sources/pong','--catalog'],
                              input=payload,capture_output=True,check=True,timeout=90,cwd=ROOT)
        check(b'PASS QMUX + PLR110 owner' in result.stdout,'missing owner result')
    return dict(firmware_sha256=BUNDLE_HASH,firmware_bytes=BUNDLE_BYTES,files_sha256=PIN,
                files_bytes=TOTAL,mcfg_bytes=SPLIT,oem_bytes=TOTAL-SPLIT,files_blocks=len(blocks),
                aggregate_bytes=BUNDLE_BYTES+TOTAL,rejected_cases=7,owner_ram_replay=owner,
                nv_included=False,device_access=False,boot_payload_changed=False,
                physical_reservation='unverified',pas='unverified')


def prepare():
    check(not DIR.parent.is_symlink() and not DIR.parent.parent.is_symlink(),'unexpected output root')
    if DIR.exists():
        return
    data, _=runpy.run_path(str(ROOT/'tools/check-plr-tftp.py'))['c11'](ROOT,True)
    meta=manifest(data)
    DIR.parent.mkdir(parents=True,exist_ok=True,mode=0o700)
    with tempfile.TemporaryDirectory(dir=DIR.parent) as temp:
        stage=Path(temp)/'ready'
        stage.mkdir(mode=0o700)
        (stage/'files.bin').write_bytes(data)
        (stage/'blocks.json').write_text(json.dumps(meta,indent=2)+'\n')
        replay(stage,False)
        check(not DIR.exists(),'staging collision')
        stage.rename(DIR)


def main():
    os.umask(0o077)
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--prepare',action='store_true',help='create missing private files from the local C11 OTA')
    parser.add_argument('--owner',action='store_true',help='also feed the complete six-file set through the owner RAM test')
    args=parser.parse_args()
    if args.prepare:
        BASE['prepare']()
        prepare()
    else:
        BASE['replay'](BASE['TARGET'])
    print(json.dumps(replay(DIR,args.owner),indent=2))


if __name__=='__main__':
    main()
