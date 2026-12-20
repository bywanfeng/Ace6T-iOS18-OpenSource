#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Stage a local-only, high-RAM transport candidate. No device or DMA paths."""
import argparse
import json
import os
from pathlib import Path
import tempfile
from plr_c11_memory import (BUNDLE_BYTES, BUNDLE_HASH, check, firmware_files,
                            make_bundle, read_partition, sha256, validate_bundle)

ROOT = Path(__file__).resolve().parents[1]
BLOCK = 1 << 20
TARGET = ROOT/'work/r58-scratch/firmware'/BUNDLE_HASH[:16]


def digest(data):
    return sha256(data).hexdigest()


def manifest(data):
    detail = validate_bundle(data)
    blocks = [digest(memoryview(data)[i:i+BLOCK]) for i in range(0, BUNDLE_BYTES, BLOCK)]
    return dict(format='PLR58OFF', image=detail, block_bytes=BLOCK, blocks=blocks,
                boot_image=False, transfer_enabled=False, authentication=False, includes_nv=False)


class Receiver:
    """Independent host buffer. No pointers from the sender and no partial publication."""
    def __init__(self, meta):
        check(meta['format'] == 'PLR58OFF' and meta['block_bytes'] == BLOCK
              and meta['image']['aligned_bytes'] == BUNDLE_BYTES and meta['image']['sha256'] == BUNDLE_HASH
              and len(meta['blocks']) == (BUNDLE_BYTES + BLOCK - 1) // BLOCK, 'transport limits')
        self.hashes = tuple(meta['blocks'])
        self.data = bytearray(BUNDLE_BYTES)
        self.cursor = 0

    def accept(self, offset, data):
        check(self.data is not None and offset == self.cursor and 0 <= offset < BUNDLE_BYTES
              and not offset % BLOCK and len(data) == min(BLOCK, BUNDLE_BYTES - offset), 'out of sequence')
        check(digest(data) == self.hashes[offset // BLOCK], 'block digest')
        self.data[offset:offset+len(data)] = data
        self.cursor += len(data)

    def rollback(self):
        self.data = None
        self.cursor = 0

    def finish(self):
        check(self.data is not None and self.cursor == BUNDLE_BYTES, 'incomplete')
        result = validate_bundle(self.data)
        self.rollback()
        return result


def replay(path):
    data, plan = path/'PLR58OFF.bin', path/'blocks.json'
    check(not path.is_symlink() and all(f.is_file() and not f.is_symlink() for f in (plan, data))
          and data.stat().st_size == BUNDLE_BYTES and plan.stat().st_size <= 8192, 'unexpected staging files')
    meta = json.loads(plan.read_bytes())
    check(meta == manifest(data.read_bytes()), 'unexpected local manifest')
    rx = Receiver(meta)
    with data.open('rb') as f:
        chunk = f.read(BLOCK)
        cases = [(1, chunk), (0, chunk[:-1]), (BUNDLE_BYTES, chunk), (0, bytes(BLOCK))]
        for offset, bad in cases:
            try:
                rx.accept(offset, bad)
            except ValueError:
                continue
            raise RuntimeError('accepted invalid block')
        rx.accept(0, chunk)
        for test in (lambda: rx.accept(0, chunk), rx.finish):
            try:
                test()
            except ValueError:
                continue
            raise RuntimeError('accepted duplicate or incomplete transfer')
        rx.rollback()
        check(rx.data is None and rx.cursor == 0, 'rollback')
        rx = Receiver(meta)
        f.seek(0)
        for off in range(0, BUNDLE_BYTES, BLOCK):
            rx.accept(off, f.read(BLOCK))
        check(not f.read(1), 'trailing bytes')
        result = rx.finish()
    return dict(image=result, negative_cases=6, replay='local RAM', device_transfer=False,
                mcfg_included=False, boot_image_changed=False, hardware_status='unverified')


def prepare():
    check(not TARGET.parent.is_symlink(), 'unexpected staging root')
    TARGET.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    if TARGET.exists():
        return replay(TARGET)
    source = firmware_files(read_partition(ROOT, 'modem'))
    bundle, _ = make_bundle(source)
    meta = manifest(bundle)
    with tempfile.TemporaryDirectory(dir=TARGET.parent) as tmp:
        stage = Path(tmp)/'new'
        stage.mkdir(mode=0o700)
        (stage/'PLR58OFF.bin').write_bytes(bundle)
        (stage/'blocks.json').write_text(json.dumps(meta, indent=2)+'\n')
        report = replay(stage)
        check(not TARGET.exists(), 'staging collision')
        stage.rename(TARGET)
    return report


if __name__ == '__main__':
    os.umask(0o077)
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--prepare', action='store_true', help='build from local C11 OTA if missing')
    args = cli.parse_args()
    print(json.dumps(prepare() if args.prepare else replay(TARGET), indent=2))
