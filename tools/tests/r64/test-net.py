#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline PLR110 data-plane A/B. Compile the staged worker with RAM-only transport."""
import argparse
import hashlib
import os
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
SCRIPTS = ROOT / 'port-full74/device/scripts'
CONTROL = {
    'Ace6tWifiNet.cpp': 'f2a1b73f0bbaef70302dec31441646b28c11260a41876225969449e022077add',
    'Ace6tWifiProbe.cpp': '0c228e3c103388e985ca7f46528d50415110d1df584d8932ba5ec7858aa48efc',
    'Ace6tWifiNet.h': 'c0f1a283a7394c46fe19e6d701e20278ee017f05cd7e7b4c195060d705ae78f6',
}


def part(text, a, b):
    start = text.index(a)
    return text[start:text.index(b, start)]


def run(tmp, stage, old):
    if old:
        for name, digest in CONTROL.items():
            assert hashlib.sha256((stage/name).read_bytes()).hexdigest() == digest, name
    net = (stage/'Ace6tWifiNet.cpp').read_text()
    probe = (stage/'Ace6tWifiProbe.cpp').read_text()

    def p(a, b):
        return part(probe, a, b)

    ring = '    void sendEthernet(' if old else '    // The WPSS worker reserves a descriptor'
    src = [
        p('uint16_t le16(', 'void observeWlanDebug('),
        p('void putLittle(', 'struct WlfwTlvWriter'),
        p('constexpr uint32_t ceShadow(', 'constexpr uint32_t kCe4HeadShadow'),
        p('constexpr unsigned kRefillRing =', 'static_assert(kDataBuffers'),
        p('constexpr unsigned kEtherHeader =', ', kEapolKeyHeader') + ';',
        p('uint16_t be16(', 'struct DhcpTrial'),
        p('struct PlrPath {', 'using ScanDataPoll'),
        part(net, '/* BUILD122_WIFI_RX_BATCH */', 'uint32_t ace6t_wifi_net_ipv4()'),
        'struct HtcProbe { Dma dma; Bar bar;',
        p('    bool dataEnabled =', '    void post(const CeTxPipe'),
        p('    int refillData()' if old else '    template <typename Receive>\n    int plrDrainRx(',
          '    // Per-attempt counters only.'),
        p(ring, '    template <unsigned Bytes>'),
        '};',
        'struct Worker { HtcProbe htc; DhcpTrace trace; PlrPath path; unsigned moved{}; int result{};',
        '    bool poll() {',
        p('        const auto serviceData = [&]() -> bool {', '        unsigned idleSpins ='),
        '    return serviceData(); } };',
    ]
    (tmp/'actual-net.inc').write_text('\n'.join(src))
    out = tmp/('r63' if old else 'r64')
    subprocess.run(['xcrun', 'clang++', '-std=c++17', '-O1', '-Wall', '-Wextra',
                    '-Werror', '-Wno-unused-const-variable', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', '-I', tmp, *(['-DR63'] if old else []),
                    HERE/'test-net.cpp', '-o', out], cwd=tmp, check=True)
    subprocess.run([out], cwd=tmp, timeout=20, check=True)


def main():
    if not __debug__:
        sys.exit('requires assertions')
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--control', type=Path, help='R63 plr-peripherals directory')
    cli.add_argument('--source', action='store_true', help='only check adapter and flow table')
    opts = cli.parse_args()
    adapter = runpy.run_path(str(SCRIPTS/'plr_wifi.py'))
    with tempfile.TemporaryDirectory(prefix='plr-wifi64-') as folder:
        tmp = Path(folder)
        if opts.source:
            # No board source or package dependencies required.
            probe = (SCRIPTS/'plr_wifi.py').read_text()
            assert 'plrDataSlot(tclTail)' in probe and 'returned.take(index)' in probe
            assert 'slot != (batch.head / 8 + sent)' in probe
            (tmp/'actual-net.inc').write_text(adapter['PATH_STATS'])
            subprocess.run(['xcrun', 'clang++', '-std=c++17', '-O1', '-DONLY_FLOW',
                            '-I', tmp, HERE/'test-net.cpp', '-o', tmp/'flow'], cwd=tmp, check=True)
            subprocess.run([tmp/'flow'], cwd=tmp, check=True)
            return
        if opts.control:
            run(tmp, opts.control.resolve(), True)
        stage = tmp/'stage'
        env = dict(os.environ, TMPDIR=folder, PLR_PROJECT_ROOT=str(ROOT), PLR_MPSS_CLIENT='0',
                   CLANG_MODULE_CACHE_PATH=str(tmp/'cache'), PYTHONDONTWRITEBYTECODE='1')
        subprocess.run([sys.executable, '-B', SCRIPTS/'plr_peripherals.py', '--stage-only', stage],
                       cwd=tmp, env=env, stdout=subprocess.DEVNULL, check=True)
        run(tmp, stage, False)
        print('PASS R64 host fixtures only. No radio, live ifnet, DNS or internet verdict.')


if __name__ == '__main__':
    main()
