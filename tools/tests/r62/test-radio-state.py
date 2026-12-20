#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""R61 device replay and read-only C11 interface checks. Prints only aggregate evidence.

Needs the original private terminal checkpoint, R61 archive/build and pinned C11
inputs. No new capture, firmware execution, mounts, device access or log export.
"""
from hashlib import sha256
import json
from pathlib import Path
import re
import runpy
import subprocess as sp
import sys

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[3]
PROJECT = ROOT.parents[2] if ROOT.parts[-3:] == ('work', 'r62-scratch', 'isolated') else ROOT
BOOT = '27dd9857c1e9f76d'
IMAGE = '86d406220df822d6c2fe85c405e767333cc2dd4249608388f9b963a761e0c151'
RAW = '8be48e939b838efbcb314de375ccea9487b86cc1f6d64dc93fd088bc723c1ac8'
CAP = Path.home()/'Library/Application Support/Ace6T-iOS18/DeviceLogs/R61'/BOOT/'terminal-20261220-094133-952128873'
OUT = PROJECT/'work/full74/out'/BOOT
BUILD = PROJECT/'work/r61-scratch/isolated/port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree/build/plr-touch'


def digest(p):
    return sha256(p.read_bytes()).hexdigest()


def receipt():
    cp = json.loads((CAP/'CHECKPOINT.json').read_bytes())
    assert cp['terminal'] and cp['boot_id'] == BOOT and cp['raw_sha256'] == RAW
    assert not (CAP/'SIMULATION.txt').exists()

    def read(name):
        p = CAP/name
        assert digest(p) == cp['files'][name]['sha256']
        if name in ('boot.json', 'submitted.json', 'r61-checks.json'):
            assert digest(OUT/name) == digest(p)
        return json.loads(p.read_bytes())

    b, sub, c = map(read, ('boot.json', 'submitted.json', 'r61-checks.json'))
    meta, end = map(read, ('xnu-usb.json', 'boot-result.json'))
    assert b['nonce'] == sub['requested_nonce'] == c['boot'] == end['boot_id'] == meta['boot_id'] == BOOT
    assert (b['machine'], b['donor'], b['build']) == ('PLR110', 'D74AP', '22G100')
    assert b['image_sha256'] == sub['image'] == c['sha256'] == cp['image_sha256'] == IMAGE
    assert b['kernel'] == c['kernel_sha256'] and not sub['partition_writes_requested']
    assert end['outcome'] == 'capture-ended' and end['phase'] == 'xnu-cdc' and end['capture'] == meta
    assert meta['state'] == 'disconnected' and not meta.get('simulation')
    assert meta['privacy'] == 'plr-local-ui-v1' and not meta['redacted_lines']
    assert meta['bytes'] == cp['raw_size'] == (CAP/'xnu.log').stat().st_size == 952128873
    assert meta['sha256'] == cp['files']['xnu.log']['sha256'] == RAW
    return c


def replay():
    # Match only complete kernel records. Join by sample ID, not line adjacency.
    groups = {}
    workers = []
    h = sha256()
    with (CAP/'xnu.log').open('rb', buffering=1 << 20) as f:
        for number, line in enumerate(f, 1):
            h.update(line)
            if not line.startswith((b'PLR MPSS v', b'PLR peers v', b'PLR radio ')):
                continue
            row = line.rstrip(b'\r\n')
            if row == b'PLR radio worker_bytes=158056 auto_start=0':
                workers.append(number)
                continue
            m = re.fullmatch(rb'PLR (MPSS|peers|radio) v(\d+) sample=(\d+)( .+)', row)
            assert m, number
            tag, version, i, fields = m.groups()
            key = int(i), tag
            assert key not in groups, number
            groups[key] = (int(version), fields)
    assert h.hexdigest() == RAW
    assert len(workers) == 1 and len(groups) == 48
    times = [None]*10 + [90, 120, 180, 300, 900, 1800]
    for i, t in enumerate(times):
        extra = b'' if t is None else f' elapsed_s={t} changed=0'.encode()
        assert groups[i, b'MPSS'] == (1 + bool(t), extra + b' result=6 items=12 state=0 restart=0'), i
        assert groups[i, b'radio'] == (2 + bool(t), extra + b' auth=0 ready=0 port_errno=50'), i
        adsp = (12, 13)[i] if i < 2 else 31
        wpss = 12 if i < 4 else 31
        assert groups[i, b'peers'] == (1, f' ref=0 adsp=0 aitems={adsp} wpss=0 witems={wpss}'.encode()), i
    print('PASS terminal SHA-256, 16 matched samples through 1800 s, MPSS 12, ADSP 12/13/31, WPSS 12/31')


def check_build(c):
    rec = json.loads((BUILD/'build.json').read_bytes())
    lib = BUILD/'libPlrTouch.a'
    assert digest(lib) == rec['archive'] == c['board_archive']
    hashes = c['bound_source_sha256']
    src = OUT/'source/device'
    assert digest(src/'scripts/plr_peripherals.py') == hashes['scripts/plr_peripherals.py']

    def staged(name, archived=True):
        p = BUILD/'plr-peripherals'/name
        assert digest(p) == rec['checks']['peripherals']['adapted'][name]
        if archived:
            assert digest(p) == hashes['package/'+name] == digest(src/'package'/name)
        return p.read_text()

    pmic = staged('Ace6tPmicPower.cpp', False)
    bus = staged('PlrPmicSmemBus.h', False)
    assert 'kSoccpHost = 19;' in pmic and 'bus.open(kSoccpHost)' in pmic and 'bus.observeMpss(' in pmic
    assert 'memory.open(0x81d00000, kSmemSize)' in bus and 'kSmemSize = 0x200000;' in bus
    assert 'smem::snapshot(memory.bytes, kSmemSize)' in bus
    assert 'peers::observe(memory.bytes, kSmemSize, o)' in bus
    snap = staged('PlrMpssSnapshot.hpp')
    assert 'kTable = kBytes - 4096' in snap and 'pair != 1 && pair != 0x10000' in snap
    assert 'kOutbound = 1, kInbound = 2, kDesc = 4, kTx = 8, kRx = 16' in snap
    for item, bit in [(428, 'Outbound'), (435, 'Inbound'), (478, 'Desc'), (479, 'Tx'), (480, 'Rx')]:
        assert f'case {item}: bit = k{bit};' in snap
    assert 'Valid = 0, BadWindow, BadTable, NoPartition, BadPartition, BadList, NoInbound,' in ' '.join(snap.split())
    assert 'cached < size ? CachedNotScanned : NoInbound' in snap
    peers = staged('PlrSmemPeers.hpp')
    assert 'Complete = 0,' in peers and 'm.items != sample.items' in peers
    assert 'in = index == 0 ? 435u' in peers and 'out = index == 0 ? 428u' in peers
    worker = staged('PlrMpssWorker.cpp')
    assert 'obs.result != smem::Valid' in worker and 'return items == 15' in worker
    for item, name in [(435, 'inbound'), (478, 'descriptor'), (479, 'tx'), (480, 'rx')]:
        assert f'case {item}: if (data != g.{name} ' in worker
    assert '!state.open || !u.hello || !u.uim.port' in worker
    assert 'route != u.generation || sample != u.sample' in worker
    assert 'detail::conflict(result.cards,result.slots)' in worker
    assert 'if (!(v & Ready)) return ENETDOWN;' in staged('PlrModemRuntime.hpp')
    for name in ('PlrMpssWorker.hpp', 'PlrMpssClient.cpp', 'PlrMpssProtocol.hpp'):
        staged(name)
    for name in ('PlrMpssWorker.o', 'PlrMpssClient.o', 'PlrModemRuntime.o', 'Ace6tPmicPower.o', 'PongModemQrtr.o'):
        data = (BUILD/name).read_bytes()
        assert sha256(data).hexdigest() == rec['objects'][name] == c['objects'][name]
        assert sp.check_output(['xcrun', 'ar', 'p', lib, name]) in (data, data + b'\n'*(-len(data) % 8))

    def names(obj, flags):
        return set(sp.check_output(['xcrun', 'nm', flags, BUILD/obj], text=True).splitlines())

    serial = c['serial_worker']
    api = {'_plr61_mpss_'+name for name in ('enter', 'pump', 'leave')}
    assert api == set(serial['consumer']) and api <= names('Ace6tPmicPower.o', '-uj')
    exports = names('PlrMpssWorker.o', '-gj')
    assert api <= exports and any('UimWorker4post' in s for s in exports)
    assert not any('UimWorker4post' in s for s in names(lib, '-uj'))
    assert set(serial['calls']) == {s for s in names('PlrMpssWorker.o', '-uj') if s.startswith('_plr59_')}
    assert c['mpss'] == 'metadata_only' and c['dormant_client'] is True
    assert not serial['activation'] and not serial['handoff_issuer']
    assert all(c[k] is False for k in ('active_modem_client', 'auto_start', 'installed_abm', 'installed_mpss_firmware'))
    assert serial['card_status'] == 'unverified'
    print('PASS R61 archive, generated PMIC observer and 5 library members, worker consumer only')


def c11():
    tests = ROOT/'tools/tests/r60'
    peers, fifo, board = [runpy.run_path(str(tests/f'test-{name}.py')) for name in ('peers', 'fifo', 'c11-board')]
    peers['board_checks'](fifo, fifo['stock_modules'](fifo['DEFAULT_IMAGE']), board)
    layout = peers['xbl_layout']()
    assert layout and (0, 1, 0x7c000) in layout


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('assertions required')
    checks = receipt()
    replay()
    check_build(checks)
    c11()
    print('R61 only | MPSS NoInbound 435, also missing 428/480 | control inactive | SIM unverified')
