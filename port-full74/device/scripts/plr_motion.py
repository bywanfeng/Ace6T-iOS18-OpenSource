# SPDX-License-Identifier: BSD-2-Clause-Patent
"""PLR110 SEE client. Adapt only the temporary peripheral sources."""
import hashlib
import json
import os
from pathlib import Path
import subprocess


def _replace(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f"PLR motion staging expected one occurrence of {old!r}")
    return text.replace(old, new)


def stage_motion(dest: Path) -> dict:
    root = Path(os.environ.get('PLR_PROJECT_ROOT', Path(__file__).resolve().parents[3]))
    src = root / 'port-full74/device/package'
    nuwa = root / 'work/ios18/nuwa/package'
    sources = {}
    for name in ('PlrMotionProtocol.hpp', 'PlrMotion.hpp', 'PlrMotion.cpp', 'PlrMotionHid.cpp'):
        data = (src / name).read_bytes()
        sources[name] = hashlib.sha256(data).hexdigest()
        (dest / name).write_bytes(data)
    # Nuwa 3a90d559. Never patch the checked-out QRTR transport.
    for name, expected in (
        ('QcomQrtr.c', 'd22ff8572b93424f1f03138204a44e10b444d0cb62b6be4f1c57b7d3b2ddbc74'),
        ('QcomQrtr.h', '3ead40f5f996497224ebef92e2e67820aa8372bab0a21646c15df954baba84f1'),
    ):
        data = (nuwa / name).read_bytes()
        if hashlib.sha256(data).hexdigest() != expected:
            raise ValueError(f"unexpected Nuwa source {name}")
        sources['nuwa/' + name] = expected
        text = data.decode()
        if name.endswith('.h'):
            text = _replace(text, 'QCOM_QRTR_MAX_REMOTE 32u', 'QCOM_QRTR_MAX_REMOTE 128u')
        else:
            # Local port 1 is a real service. Client ports are unadvertised.
            anchor = 'static void announce(QcomQrtr *q, unsigned i)\n{'
            text = _replace(text, anchor, anchor + '\n    if (!q->local[i].service) return;')
            # Cap the TX frame on stack. The largest outgoing message is a SERVLOC
            # answer listing the three PDs. RX uses 4 KiB static GLINK intents.
            text = _replace(text, '#define MAX_PACKET 512u', '#define MAX_PACKET 256u')
            text = _replace(text, '    uint8_t packet[MAX_PACKET];',
                            '    if (length > MAX_PACKET - QCOM_QRTR_HEADER) return -1;\n'
                            '    uint8_t packet[MAX_PACKET];')
        (dest / name).write_text(text)

    adsp = dest / 'Ace6tAdsp.cpp'
    text = adsp.read_text()
    anchor = '#include "Adsp/ShengGpr.h"'
    text = _replace(text, anchor, anchor + '\n#include "PlrMotion.hpp"')
    anchor = '    const int status = bus.initGlink(link, kLpAssClient);\n    if (status) return status;'
    text = _replace(text, anchor, anchor + '\n    plr_motion_open(&link);')
    # Service HELLO and SERVLOC throughout DSP startup. Never start stream
    # discovery until WPSS has been released by the owning ADSP worker.
    anchor = '        bus.pollGlink(link);\n        store(GlinkState,'
    text = _replace(text, anchor, '        bus.pollGlink(link);\n        plr_motion_poll(false);\n        store(GlinkState,')
    anchor = '    else bus.pollGlink(link);\n}'
    text = _replace(text, anchor, '    else bus.pollGlink(link);\n    plr_motion_poll(false);\n}')
    anchor = '            pollAudioGlink(bus);\n            while (queue.count'
    text = _replace(text, anchor, '            pollAudioGlink(bus);\n            plr_motion_poll(true);\n            while (queue.count')
    anchor = 'int runAdsp() {'
    text = _replace(text, anchor, '''// The ADSP GLINK has exactly one owner. No new rail or AOSS commands.
void maintainMotion(Ace6tSmemBus &bus) {
    if (!plr_motion_opened()) return;
    startPendingWifi();
    while (!link.broken && plr_motion_poll(true)) {
        IOSleep(5);
        bus.pollGlink(link);
    }
    plr_motion_finish();
}

int runAdsp() {''')
    anchor = '    if (initialState & kReady) return queryApm(bus);'
    text = _replace(text, anchor, '''    if (initialState & kReady) {
        status = queryApm(bus);
        maintainMotion(bus);
        return status;
    }''')
    anchor = '                status = sensorsOnly ? queryApm(bus) : queryApm(bus, &dma, &rpc);'
    text = _replace(text, anchor, anchor + '\n                maintainMotion(bus);')
    adsp.write_text(text)
    return sources


def build_motion(a, dest: Path):
    from plr_build import project, dispatch, output
    sdk = Path(subprocess.check_output(['xcrun', '--sdk', 'macosx', '--show-sdk-path'], text=True).strip())
    headers = sdk / 'System/Library/Frameworks/Kernel.framework/Headers'
    integer_only = ['-mgeneral-regs-only']
    a.compile(dest / 'QcomQrtr.c', integer_only)
    a.compile(dest / 'PlrMotion.cpp', integer_only)
    obj = a.compile(dest / 'PlrMotionHid.cpp', [*integer_only, '-idirafter', str(headers)], late=True)
    # Use only the same 22G100 IOHIDDevice bindings supplied by PlrTouchDevice.
    fixture = json.loads((project / 'work/island/hid-device-22G100-d74ap.json').read_text())
    slots = dispatch(obj, '__ZTV12PlrMotionHid')
    assert len(slots) == len(fixture['slots']) == 207
    need = {sym for sym in output('nm', '-uj', obj).splitlines() if '11IOHIDDevice' in sym}
    touch = a.out / 'PlrTouchDevice.late.o'
    existing = {sym for sym in output('nm', '-uj', touch).splitlines() if '11IOHIDDevice' in sym}
    assert need and need <= existing, sorted(need - existing)
    bindings = {sym: int(addr, 16) for sym, addr in fixture['bindings'].items()}
    for (sym, _), (addr, _) in zip(dispatch(touch, '__ZTV14PlrTouchDevice'), fixture['slots']):
        if sym in existing:
            bindings[sym] = int(addr, 16)
    for index, ((sym, attr), (address, div)) in enumerate(zip(slots, fixture['slots'])):
        assert attr == (1, 0, int(div, 16), 1) and 'pure_virtual' not in sym
        if sym in need:
            assert index != 180 and bindings[sym] == int(address, 16)


def _self_test() -> None:
    import tempfile
    from plr_peripherals import stage_peripherals
    root = Path(os.environ.get('PLR_PROJECT_ROOT', Path(__file__).resolve().parents[3]))
    package = root / 'port-full74/device/package'
    ace = root / 'work/board/pinned/UniXNU-ace6t-ios27/board/package'
    base = root / 'work/r57-scratch/motion'
    base.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='test-', dir=base) as scratch:
        out = Path(scratch)
        stage = out / 'stage'
        stage_peripherals(ace, stage)
        for header in ['IOKit/IOLib.h', 'kern/clock.h', 'pexpert/pexpert.h']:
            (out / header).parent.mkdir(exist_ok=True)
            (out / header).touch()
        flags = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-O1', '-g',
                 '-Wall', '-Wextra', '-Werror', '-I' + str(out), '-I' + str(stage), '-I' + str(ace)]
        objects = []
        for src in (stage / 'QcomQrtr.c', ace / 'Adsp/QcomGlink.c'):
            dst = out / (src.stem + '.o')
            subprocess.run(['xcrun', 'clang', *flags, '-c', src, '-o', dst], cwd=out, check=True)
            objects.append(dst)
        hid = root / 'work/xnu-build/source/IOHIDFamily'
        parser_sources = sorted((hid / 'IOHIDSystem/IOHIDDescriptorParser').glob('*.c'))
        if parser_sources:
            headers = ['-I' + str(hid / part) for part in ('IOHIDSystem/IOKit/hidsystem', 'IOHIDFamily')]
            subprocess.run(['xcrun', 'clang', '-O1', '-fsanitize=address', *headers,
                            '-c', *parser_sources], cwd=out, check=True)
            objects.extend(sorted(out.glob('HID*.o')))
            flags.extend(['-DPLR_APPLE_PARSER=1', *headers])
        else:
            print('SKIP descriptor check, local IOHIDFamily sources missing')
        exe = out / 'check'
        subprocess.run(['xcrun', 'clang++', '-std=c++17', *flags, package / 'PlrMotionHostTest.cpp',
                        *objects, '-o', exe], cwd=out, check=True)
        subprocess.run([exe], cwd=out, check=True)


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--self-test', action='store_true', required=True, help='run the host-only GLINK simulation')
    parser.parse_args()
    _self_test()
