#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Pack PLR110 firmware and optional userspace addons into an NGPUADD2 archive.

Binary format (matches UniXNU scripts/make-gpu-addon.py & DarwinBoot-PLR.c):
  Header: "NGPUADD2", u32 count, u32 0, u64 total_bytes
  Entry:  u32 name_bytes (incl. NUL, <= 160), u32 mode, u64 raw_size, u64 packed_size,
          name padded to 8 bytes, zlib (level 9) stream padded to 8 bytes.

Required input:
  device/wifi/* (all 16 WCN7750 firmware files) -> fw/wifi/wcn7750/<name>

Optional inputs (included automatically when non-empty):
  work/plr110-fw-cache/adsp and tfa     -> fw/adsp/<rel>
  work/full74/addon-stage/addons/*      -> addons/<rel>
  work/full74/addon-stage/audio/*       -> audio/<rel>
  work/full74/addon-stage/input-bin/*   -> input-bin/<rel>
  work/full74/addon-stage/daemons/*     -> daemons/<rel>
"""
import argparse
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

MAX_ADDON_BYTES = 43_007_120  # R57 upper bound. payload.py also checks the actual 128 MiB FAT.
REQUIRED_WIFI_FILES = (
    'aux_ucode.elf',
    'bdwlan.elf',
    'phy_ucode.elf',
    'qdss_trace_config_perf_v1.cfg',
    'regdb.bin',
    'wpss.mdt',
    'wpss.b01',
    'wpss.b02',
    'wpss.b03',
    'wpss.b04',
    'wpss.b05',
    'wpss.b06',
    'wpss.b07',
    'wpss.b08',
    'wpss.b09',
    'wpss.b10',
)


def _pad8(data: bytes) -> bytes:
    return data + bytes(-len(data) % 8)


def _mode_for(prefix: str, rel: str, path: Path) -> int:
    if prefix == 'camera' and rel == 'H13ISP.mediacapture':
        return 0o755
    if prefix == 'input-bin':
        return 0o755
    if prefix == 'addons':
        if path.name == 'NativeAdrenoMetal' or path.suffix == '.dylib':
            return 0o755
        return 0o644
    if prefix == 'audio':
        if (
            rel == 'Ace6tAudio.driver/Ace6tAudio'
            or 'Ace6tAudio.driver/Contents/MacOS/' in rel
        ):
            return 0o755
        return 0o644
    return 0o644


def collect_entries(root: Path) -> list[tuple[str, int, bytes]]:
    entries: list[tuple[str, int, bytes]] = []
    seen: set[str] = set()

    def add_file(arc_name: str, mode: int, path: Path) -> None:
        if arc_name in seen:
            raise ValueError(f'duplicate addon path: {arc_name}')
        encoded = arc_name.encode('ascii') + b'\0'
        if len(encoded) < 2 or len(encoded) > 160 or arc_name.startswith('/') or '..' in arc_name.split('/'):
            raise ValueError(f'invalid addon path: {arc_name}')
        if mode & ~0o777:
            raise ValueError(f'invalid addon mode {mode:o} for {arc_name}')
        seen.add(arc_name)
        entries.append((arc_name, mode, path.read_bytes()))

    wifi_dir = root / 'device/wifi'
    if not wifi_dir.is_dir():
        raise FileNotFoundError(f'missing required WCN7750 firmware directory: {wifi_dir}')
    missing = [name for name in REQUIRED_WIFI_FILES if not (wifi_dir / name).is_file()]
    if missing:
        raise FileNotFoundError(f'missing required WCN7750 firmware file(s): {missing}')
    for name in REQUIRED_WIFI_FILES:
        add_file(f'fw/wifi/wcn7750/{name}', 0o644, wifi_dir / name)

    # Use the same MDT rule as QcomMdt + Ace6tAdsp::loadSegments. Do not
    # include hash tables, metadata segments or memory-only sections twice.
    cache = root / 'work/plr110-fw-cache'
    for image in ('adsp', 'adsp_dtb'):
        mdt = cache / 'adsp' / (image + '.mdt')
        data = mdt.read_bytes()
        assert data[:6] == b'\x7fELF\x01\x01', mdt
        phoff, = struct.unpack_from('<I', data, 28)
        stride, count = struct.unpack_from('<HH', data, 42)
        assert stride == 32 and phoff + count * stride <= len(data)
        add_file('fw/adsp/' + mdt.name, 0o644, mdt)
        loads = []
        for i in range(count):
            kind, _, _, _, size, _, flags, _ = struct.unpack_from('<8I', data, phoff + i * stride)
            if kind != 1 or not size or ((flags >> 24) & 7) in (2, 7):
                continue
            segment = mdt.with_suffix(f'.b{i:02d}')
            assert segment.stat().st_size == size, segment
            add_file('fw/adsp/' + segment.name, 0o644, segment)
            loads.append(i)
        assert loads == ([*range(1, 19), *range(20, 47)] if image == 'adsp' else [1]), loads
    # C.11 modules must match the device firmware. Hash the bytes actually queued,
    # not a preliminary read of the same path.
    for direction, size, expected in (
        ('rx', 240612, '32fd5ab0135b1e4f537d532dd4771219859506a7e8c031d387aec0217cc6ec45'),
        ('tx', 13484, '081d21f6e322df95094d265a1b3267fd7631ae67c80b79448f2a81b79039398c'),
    ):
        module = cache / 'adsp' / f'libtfadsp_sb5_5_{direction}.so'
        add_file('fw/adsp/' + module.name, 0o644, module)
        data = entries[-1][2]
        if len(data) != size or hashlib.sha256(data).hexdigest() != expected:
            raise ValueError(f'Unexpected C.11 audio module: {module.name}')
    exporter = root / 'work/board/pinned/UniXNU-ace6t-ios27/board/scripts/export-ace6t-tfa-profile.py'
    with tempfile.TemporaryDirectory() as tmp:
        profile = Path(tmp) / 'plr110-tfa-speaker.bin'
        subprocess.run([sys.executable, '-B', exporter, cache / 'tfa/tfa98xx.cnt',
                        profile, '--binary'], check=True)
        assert profile.stat().st_size == 608 and profile.read_bytes()[:8] == b'TFA42\x002\x00'
        add_file('fw/adsp/' + profile.name, 0o644, profile)

    from plr_acdb import files as speaker_calibration
    for graph in speaker_calibration(cache / 'tfa'):
        add_file('fw/adsp/' + graph.name, 0o644, graph)

    # Keep only the ORNE TLV + matching NVM/calibration pair. No mbn duplicate.
    for name, kind in [('ornbtfw10.tlv', 1), ('ornnv10.bin', 2), ('ornbcscal10.bin', 2)]:
        blob = cache / 'bt' / name
        data = blob.read_bytes()
        assert data[0] == kind and int.from_bytes(data[1:4], 'little') + 4 == len(data)
        if kind == 2:
            assert data[16:].startswith(b'BTFW.ORNE.')
        add_file('fw/bt/' + name, 0o644, blob)

    optional_dirs = (
        ('camera', root / 'work/full74/addon-stage/camera'),
        ('camera-d74', root / 'work/full74/addon-stage/camera-d74'),
        ('audio-tunings', root / 'work/full74/addon-stage/audio-tunings'),
        ('etc/logdump', root / 'work/full74/addon-stage/etc/logdump'),
        ('wallpaper', root / 'work/full74/addon-stage/wallpaper'),
        ('addons', root / 'work/full74/addon-stage/addons'),
        ('audio', root / 'work/full74/addon-stage/audio'),
        ('input-bin', root / 'work/full74/addon-stage/input-bin'),
        ('daemons', root / 'work/full74/addon-stage/daemons'),
        ('xpc', root / 'work/full74/addon-stage/xpc'),
    )
    for prefix, folder in optional_dirs:
        if not folder.is_dir():
            continue
        for path in sorted(p for p in folder.rglob('*') if p.is_file()):
            rel = path.relative_to(folder).as_posix()
            add_file(f'{prefix}/{rel}', _mode_for(prefix, rel, path), path)

    from plr_voice_hal import extend
    extend(root, entries)
    return entries


def build_blob(entries: list[tuple[str, int, bytes]]) -> tuple[bytes, int]:
    body = bytearray()
    raw_total = 0
    for name, mode, data in entries:
        encoded = name.encode('ascii') + b'\0'
        packed = zlib.compress(data, 9)
        if not packed:
            raise ValueError(f'empty zlib output for {name}')
        raw_total += len(data)
        body.extend(struct.pack('<IIQQ', len(encoded), mode, len(data), len(packed)))
        body.extend(_pad8(encoded))
        body.extend(_pad8(packed))
    total = 24 + len(body)
    if total > MAX_ADDON_BYTES:
        raise ValueError(f'NGPUADD2 blob {total} bytes exceeds limit {MAX_ADDON_BYTES}')
    blob = b'NGPUADD2' + struct.pack('<IIQ', len(entries), 0, total) + bytes(body)
    return blob, raw_total


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True, help='Output .gpuaddon path')
    parser.add_argument('--root', type=Path, default=None, help='Repository root override')
    args = parser.parse_args()

    root = (args.root or Path(__file__).resolve().parents[3]).resolve()
    output = args.output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)

    entries = collect_entries(root)
    blob, raw_total = build_blob(entries)
    digest = hashlib.sha256(blob).hexdigest()

    fd, tmp_name = tempfile.mkstemp(dir=output.parent, prefix=output.name + '.', suffix='.tmp')
    try:
        with os.fdopen(fd, 'wb') as f:
            f.write(blob)
        os.replace(tmp_name, output)
    except Exception:
        Path(tmp_name).unlink(missing_ok=True)
        raise

    print(
        f'NGPUADD2: {output} | files={len(entries)} raw={raw_total}B '
        f'packed={len(blob)}B sha256={digest}'
    )
    return 0


if __name__ == '__main__':
    sys.exit(main())
