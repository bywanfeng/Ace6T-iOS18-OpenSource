#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check MPSS host handoff against an unconsumed Answer. No device or network access."""
import argparse
from hashlib import sha256
import os
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
DEVICE = ROOT/'port-full74/device'
PKG = DEVICE/'package'
ACE = ROOT/'work/board/pinned/UniXNU-ace6t-ios27/board/package'
SOURCES = ('PlrModemRuntime.cpp', 'PlrModemRuntime.hpp', 'PlrMpssClient.cpp',
           'PlrMpssOwner.hpp', 'PlrMpssLink.hpp', 'PlrMpssQmux.hpp')
R60 = 'd87458b0e98125c332d178db4bfddec2820d481bbbc8194d735aaa833dfdac67'
CASES = ('ok', 'heartbeat', 'before-expiry', 'expiry', 'rollback', 'owner-stall',
         'fatal', 'restart', 'no-ready', 'stop', 'shutdown', 'missing', 'bad-inbound',
         'reacquire', 'attach-expired', 'attach-future', 'old-poll', 'poll-stall', 'new-queue')


def extract(text, start, stop):
    if text.count(start) != 1:
        raise ValueError('Source anchor missing or ambiguous: '+start)
    left = text.index(start)
    return text[left:text.index(stop, left)]


def source_only(dest, build, run):
    dest.mkdir()
    # Only QueryState precedes Link. Omit its hardware transport include.
    link = (PKG/'PlrMpssLink.hpp').read_text()
    query = extract(link, '#pragma once', 'struct Link : QueryState')
    query = query.replace('#include "PlrMpssGlink.h"\n', '')
    (dest/'PlrMpssLink.hpp').write_text(query+'}\n')
    (dest/'PlrMpssQmux.hpp').write_bytes((PKG/'PlrMpssQmux.hpp').read_bytes())
    owner = (PKG/'PlrMpssOwner.hpp').read_text()
    guard = extract(owner, '    static bool hostCurrent(', '    void cancelTx(')
    host = extract(owner, '    bool bindHost(', '    // Called on the owner thread')
    (dest/'host-current.inc').write_text(guard+host)
    run(*build, '-I', dest, '-I', PKG, HERE/'test-owner-handoff.cpp', '-o', dest/'source')
    run(dest/'source')


def integration(dest, build, run, pong, baseline):
    stage = dest/'stage'
    dest.mkdir()
    env = {'PLR_PROJECT_ROOT': str(ROOT), 'PLR_MPSS_CLIENT': '1', 'PLR_PONG_DIR': str(pong)}
    run(sys.executable, '-B', DEVICE/'scripts/plr_peripherals.py', '--stage-only', stage,
        '--ace', ACE, extra=env, silent=True)
    for name in SOURCES:
        if (stage/name).read_bytes() != (PKG/name).read_bytes():
            raise ValueError('Staged input differs: '+name)
    bus = (stage/'PlrPmicSmemBus.h').read_text()
    (dest/'observer.inc').write_text(extract(bus, '    unsigned observeMpss(',
                                              '    int open(uint16_t remoteHost)'))
    # Compile the two complete board translation units. Only the kernel clock
    # primitives are replaced by deterministic host time. No SMC implementation.
    (dest/'kern').mkdir()
    (dest/'IOKit').mkdir()
    (dest/'IOKit/IOLib.h').write_text('#pragma once\n')
    (dest/'kern/clock.h').write_text('''#pragma once
#include <stdint.h>
extern uint64_t simulatedMs;
inline uint64_t mach_absolute_time() { return simulatedMs * 24000; }
inline void absolutetime_to_nanoseconds(uint64_t t, uint64_t *ns) { *ns = t / 24 * 1000; }
''')
    run(*build, '-I', stage, '-I', dest, '-I', ACE, stage/'PlrMpssClient.cpp',
        stage/'PlrModemRuntime.cpp', stage/'PongModemQrtr.cpp', HERE/'test-owner-handoff-local.cpp',
        '-o', dest/'rings')
    for case in CASES:
        run(dest/'rings', case, '0' if baseline else '1')
    if baseline:
        print('REPRODUCED R60 stale results in RAM. This mode does not test the fix.')
    else:
        print(f'PASS owner handoff, {len(CASES)} PMIC + C ABI + GLINK RAM cases')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--local', action='store_true', help='also build actual pinned board components')
    parser.add_argument('--pong', type=Path, default=os.environ.get('PLR_PONG_DIR'),
                        help='local pinned PongModemQrtr.cpp and .h directory')
    parser.add_argument('--r60-baseline', action='store_true', help='reproduce on the exact older sources')
    args = parser.parse_args()
    if not __debug__:
        parser.error('Python assertions must be enabled')
    if args.local and not args.pong:
        parser.error('--local needs --pong or PLR_PONG_DIR')
    if args.r60_baseline:
        digest = sha256(b''.join(sha256((PKG/f).read_bytes()).digest() for f in SOURCES))
        if not args.local or digest.hexdigest() != R60:
            parser.error('--r60-baseline requires --local and the six unmodified R60 inputs')
    build = [os.environ.get('CXX', 'clang++'), '-std=c++17', '-O1', '-fno-rtti', '-fno-exceptions',
             '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
             '-I', HERE.parent/'r58']
    with tempfile.TemporaryDirectory(prefix='plr-handoff-') as folder:
        out = Path(folder).resolve()

        def run(*cmd, extra=None, silent=False):
            env = dict(os.environ, TMPDIR=str(out), CLANG_MODULE_CACHE_PATH=str(out/'cache'),
                       PYTHONDONTWRITEBYTECODE='1')
            env.update(extra or {})
            subprocess.run(cmd, cwd=out, env=env, check=True, stdin=subprocess.DEVNULL,
                           stdout=subprocess.DEVNULL if silent else None)

        if not args.r60_baseline:
            source_only(out/'core', build, run)
        if args.local:
            integration(out/'local', build, run, args.pong.resolve(), args.r60_baseline)


if __name__ == '__main__':
    main()
