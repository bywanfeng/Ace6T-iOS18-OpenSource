"""Read-only verification of a newly generated local batch, without USB or mounts.

This does not change or replace the historical R55 fixed-manifest verifier.
The local manifest is checked for consistency, not treated as a trust anchor.
Both reconstructed frame streams must match the pinned original Apple images.
"""
import hashlib
import json
from pathlib import Path
import shutil
import stat
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def require(ok, detail):
    if not ok:
        raise ValueError(detail)


def main():
    base = ROOT/'work/fw-d74/out'
    rows = json.loads((base/'media.json').read_bytes())
    pins = json.loads(Path(__file__).with_name('inputs.json').read_bytes())['volumes']
    require(len(rows) == 38, 'expected 38 slots')
    media = base/'media/PLR110'
    require({p.name for p in media.iterdir()} == {f'V{i:02}.BIN' for i in range(38)},
            'unexpected staging directory entries')
    for i, row in enumerate(rows):
        path = media/f'V{i:02}.BIN'
        info = path.lstat()
        require(row['slot'] == i and row['file'] == path.name and
                stat.S_ISREG(info.st_mode) and stat.S_IMODE(info.st_mode) == 0o400 and
                info.st_size == row['n'] and 0 < row['n'] <= 256 << 20, f'slot {i}: metadata')
        with path.open('rb') as f:
            require(hashlib.file_digest(f, 'sha256').hexdigest() == row['sha256'],
                    f'slot {i}: digest')
    zstd = shutil.which('zstd')
    require(zstd, 'zstd is required')
    for name, slots in [('SystemOS', range(3, 9)), ('OS', range(11, 38))]:
        digest, size = hashlib.sha256(), 0
        process = subprocess.Popen([zstd, '-qdc', '--',
                                    *[str(media/f'V{i:02}.BIN') for i in slots]],
                                   stdout=subprocess.PIPE)
        try:
            for block in iter(lambda: process.stdout.read(4 << 20), b''):
                size += len(block)
                require(size <= pins[name]['image_bytes'], name + ': excess output')
                digest.update(block)
        except BaseException:
            process.kill()
            process.wait()
            raise
        finally:
            process.stdout.close()
        require(process.wait() == 0, name + ': decompression failed')
        require(size == pins[name]['image_bytes'] and
                digest.hexdigest() == pins[name]['image_sha256'], name + ': original image mismatch')
        print('PASS reconstructed', name, size, 'bytes; pinned original SHA-256', flush=True)
    print('PASS local batch 38/38 staged files;', sum(r['n'] for r in rows), 'transport bytes')
    print('Host verification only; firmware, kernel and hardware acceptance remain separate.')


if __name__ == '__main__':
    main()
