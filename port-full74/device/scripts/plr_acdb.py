# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Extract or verify only the PLR110 playback and speaker-protection graphs.

The official AudioReach graphservices checkout is an offline build input.
Use python3 -B plr_acdb.py PATH_TO_GRAPH_SERVICES to regenerate the cache.
"""
import argparse
import hashlib
from pathlib import Path
import subprocess
import tempfile

REV = 'fd23d3f6eb060943ba637c819735cfc4f8d47934'
ACDB = '83323fe398584780789ed77de87c6d8021dea587ad1fe5bd41dfd2e1500a4368'
TFA = '9f8487bf4a07d86272c22e2b0984f6abe5f55d391af869182bd547a6dd017fd5'
TABLE = {
    'speaker-graph': (3072, '7b004a6af03bcf7f20b8911b7876cddcfbd7ebba464c72d65e3b4ae80611072e'),
    'vi-graph': (608, '45c1bb4d9d264dad6e8fa194cf91f34b2150563491616fa9ab50d9b114c8b313'),
    'vi-cal': (576, '0a4922f19adfac8b5f758e6e8be7ed91d06036b134f589949eed3a9933c3f015'),
    'speaker-cal': (6904, 'f9a4038aab4217447b15de8fc81022261b6182c4bddd26d13a9f393ef1755872'),
    'speaker-volume': (176, 'd01b6f51ab6daec38818d3889011e2127e3adfc8f8003a4596a6d071a5b052f2'),
}


def check_file(path, digest, length=None):
    data = path.read_bytes()
    if ((length is not None and len(data) != length) or hashlib.sha256(data).hexdigest() != digest):
        raise ValueError(f'unexpected PLR110 calibration file {path}')
    return path


def files(cache):
    check_file(cache / 'tfa98xx.cnt', TFA)
    check_file(cache / 'acdb_cal.acdb', ACDB)
    return [check_file(cache / f'plr110-{name}.bin', digest, n) for name, (n, digest) in TABLE.items()]


def extract(root, gs):
    def git(*args):
        return subprocess.check_output(['git', '-C', gs, *args], text=True).strip()
    if git('rev-parse', 'HEAD') != REV or git('status', '--porcelain', '--', 'acdb', 'ar_osal'):
        raise ValueError(f'expected pristine AudioReach/audioreach-graphservices {REV}')
    cache = root / 'work/plr110-fw-cache/tfa'
    check_file(cache / 'tfa98xx.cnt', TFA)
    check_file(cache / 'acdb_cal.acdb', ACDB)
    exporter = root / 'work/board/pinned/UniXNU-ace6t-ios27/board/scripts/export-ace6t-speaker-graph.c'
    osal = gs / 'ar_osal/src/linux'
    with tempfile.TemporaryDirectory() as tmp:
        temp = Path(tmp)
        binary = temp / 'export'
        subprocess.run(['xcrun', 'clang', '-DAR_OSAL_USE_SYSLOG', '-std=gnu11', '-O2',
                        '-Wno-incompatible-pointer-types', '-Wno-format', '-Wno-address-of-packed-member',
                        '-I', gs / 'acdb/api', '-I', gs / 'acdb/inc', '-I', gs / 'ar_osal/api',
                        *sorted((gs / 'acdb/src').glob('*.c')),
                        *(osal / f'ar_osal_{x}.c' for x in ('file_io', 'heap', 'string', 'mem_op', 'mutex', 'log')),
                        exporter, '-o', binary], check=True)
        outputs = [temp / f'plr110-{name}.bin' for name in TABLE]
        subprocess.run([binary, 'work/plr110-fw-cache/tfa/acdb_cal.acdb', *outputs], cwd=root, check=True)
        for output, (size, sha) in zip(outputs, TABLE.values()):
            check_file(output, sha, size)
            if (cache / output.name).exists():
                check_file(cache / output.name, sha, size)
        for output in outputs:
            target = cache / output.name
            if not target.exists():
                with target.open('xb') as f:
                    f.write(output.read_bytes())
    print('PLR110 verified graph and calibration bytes', sum(p.stat().st_size for p in files(cache)))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('graphservices', type=Path)
    extract(Path(__file__).resolve().parents[3], parser.parse_args().graphservices.resolve())
