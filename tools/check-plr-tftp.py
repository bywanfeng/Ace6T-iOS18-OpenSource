#!/usr/bin/env python3
"""Run the host-only TFTP callback suite. --ota supplies genuine C11 files through an anonymous pipe."""
import argparse
import json
import os
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile

TOOLS = Path(__file__).resolve().parent
ROOT = TOOLS.parent


def c11(root, oem):
    sys.path.insert(0, str(root / 'tools'))
    try:
        m = runpy.run_path(str(root / 'tools/check-plr-mcfg.py'))
    finally:
        sys.path.pop(0)
    image = m['read_partition'](root, 'modem')
    files = m['mcfg_files'](image)
    facts = m['metadata'](files, False)
    data = b''.join(files[key] for key in m['allowed']())
    if len(data) != facts['exact_allowlist']['bytes'] or len(data) != 309991:
        raise ValueError('unexpected C11 catalog size')
    if oem:
        extra, info = runpy.run_path(str(TOOLS / 'tests/r59/tftp-c11.py'))['inspect'](image)
        return data + extra, info
    return data, None


def pong(root, sources, transport, stage, env):
    runpy.run_path(str(root / 'port-full74/device/scripts/plr_mpss_pong.py'))['stage'](sources, stage)
    runpy.run_path(str(root / 'port-full74/device/scripts/plr_mpss_link.py'))['stage'](root, stage)
    obj = stage / 'glink.o'
    subprocess.run(['clang', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-c',
                    stage / 'PlrMpssGlink.c', '-o', obj], check=True, cwd=stage, env=env)
    qrtr = stage / 'qrtr.o'
    subprocess.run(['clang++', '-std=c++17', '-fno-rtti', '-fno-exceptions', '-O1', '-Wall', '-Wextra',
                    '-Werror', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', '-I', stage, '-c', stage / 'PongModemQrtr.cpp', '-o', qrtr],
                   check=True, cwd=stage, env=env)
    return ['-DPLR_TEST_PONG', '-I', stage, '-I', transport, qrtr, obj]


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--root', type=Path, default=ROOT)
    cli.add_argument('--ota', action='store_true')
    cli.add_argument('--oem', action='store_true', help='opt into the C11 OEM process read-only mapping test')
    cli.add_argument('--pong', type=Path, help='add the pinned Pong QRTR source directory and GLINK rings')
    cli.add_argument('--transport', type=Path, help='optional directory of staged PlrMpssPong.hpp')
    args = cli.parse_args()
    if (args.pong or args.oem) and not args.ota:
        cli.error('--pong and --oem require --ota')
    root = args.root.resolve()
    scratch = root / 'work/r59-scratch/tftp/tmp'
    scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=scratch, prefix='tftp-') as folder:
        env = dict(os.environ, TMPDIR=folder)
        binary = Path(folder) / 'check'
        package = 'port-full74/device/package'
        flags = ['clang++', '-std=c++17', '-fno-rtti', '-fno-exceptions', '-O1', '-Wall', '-Wextra', '-Werror',
                 '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I', ROOT / package,
                 '-I', root / package, TOOLS / 'tests/r59/test-tftp.cpp', '-o', binary]
        if args.pong:
            transport = args.transport.resolve() if args.transport else root / package
            flags[1:1] = pong(root, args.pong.resolve(), transport, Path(folder), env)
        if sys.platform != 'darwin':
            flags.append('-lcrypto')
        subprocess.run(flags, cwd=folder, env=env, check=True)
        payload, info = c11(root, args.oem) if args.ota else (b'', None)
        result = subprocess.run([binary] + (['--oem' if args.oem else '--c11'] if args.ota else []),
                                cwd=folder, env=env,
                                check=True, input=payload, stdout=subprocess.PIPE, timeout=60)
        report = json.loads(result.stdout)
        report.update(c11=args.ota, pong_glink=bool(args.pong), hardware_status='unverified', radio_access=False)
        if info:
            report['oem'] = info
        print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
