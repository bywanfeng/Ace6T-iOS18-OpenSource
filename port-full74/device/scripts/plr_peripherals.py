#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Stage and compile PLR110 PMIC power, WCN7750 Wi-Fi, ADSP, and Audio HAL sources.

Adapts pinned UniXNU-ace6t-ios27 (a92ee1d8) peripheral sources for port-full74:
- Strips PE_state.deviceTreeHead - 0x800 diagnostic writes (absent on RAM boot).
- Removes ace6t_wdt_start/ace6t_wdt_window and ace6t_a829_desktop_vote externals.
- Corrects ADSP PAS region size from 0x4b00000 to PLR110 C.11 live.dts 0x4800000.
- Grants coreaudiod alongside audiomxd,mediaserverd on Ace6tAudioUserClient.
- Preserves exact basenames for late_object C++ constructor symbols.

Standalone dry-run (no compilation):
  python3 -B port-full74/device/scripts/plr_peripherals.py --stage-only /tmp/plr-periph-check
"""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys

ACE_PIN = 'a92ee1d81f45e6dbebe28abe8bc8429e75587d9c'
ADSP_C_FILES = (
    'AdspFirmware.c',
    'QcomGlink.c',
    'QcomMdt.c',
    'QcomQmp.c',
    'QcomRpmh.c',
    'QcomSmem.c',
    'QcomSmp2p.c',
    'ShengGpr.c',
)


def _sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def _replace_once(text: str, old: str, new: str, label: str) -> str:
    count = text.count(old)
    assert count == 1, f'{label}: expected 1 match, got {count}'
    return text.replace(old, new, 1)


def stage_peripherals(ace: Path, dest: Path) -> dict:
    """Copy and adapt PLR110 peripheral sources into dest. Never invokes a compiler."""
    dest.mkdir(parents=True, exist_ok=True)
    staged = {}
    sources = {}

    # 1. Ace6tPmicPower.cpp (verbatim; no deviceTreeHead writes)
    pmic_src = ace / 'Ace6tPmicPower.cpp'
    pmic_text = pmic_src.read_text()
    assert 'deviceTreeHead' not in pmic_text, 'unexpected deviceTreeHead in Ace6tPmicPower.cpp'
    pmic_dst = dest / 'Ace6tPmicPower.cpp'
    pmic_dst.write_text(pmic_text)
    staged['Ace6tPmicPower.cpp'] = pmic_dst
    sources['Ace6tPmicPower.cpp'] = _sha256(pmic_src)

    # 2. Ace6tWifiProbe.cpp (drop ace6t_a829_desktop_vote external)
    wifi_src = ace / 'Ace6tWifiProbe.cpp'
    wifi_text = wifi_src.read_text()
    wifi_text = _replace_once(
        wifi_text,
        'extern "C" uint32_t ace6t_a829_desktop_vote(void);\n',
        '',
        'Ace6tWifiProbe desktop_vote decl',
    )
    wifi_text = _replace_once(
        wifi_text,
        'htt[15] = ace6t_a829_desktop_vote();',
        'htt[15] = 0u;',
        'Ace6tWifiProbe desktop_vote call',
    )
    assert 'deviceTreeHead' not in wifi_text, 'unexpected deviceTreeHead in Ace6tWifiProbe.cpp'
    assert 'ace6t_a829_desktop_vote' not in wifi_text, 'leftover ace6t_a829_desktop_vote'
    wifi_dst = dest / 'Ace6tWifiProbe.cpp'
    wifi_dst.write_text(wifi_text)
    staged['Ace6tWifiProbe.cpp'] = wifi_dst
    sources['Ace6tWifiProbe.cpp'] = _sha256(wifi_src)

    # Keep the board's first 12 channels for firmware with small WMI
    # credits. Extend passive discovery to Nuwa's 26 frequencies. Association
    # remains subject to the firmware regulatory TLVs and the rate checks.
    channels = ace / 'Ace6tWifiNet.h'
    sources[channels.name] = _sha256(channels)
    original = '2412, 2437, 2462, 5180, 5200, 5220, 5240, 5745, 5765, 5785, 5805, 5825,'
    extra = '2417, 2422, 2427, 2432, 2442, 2447, 2452, 2457, 2467, 2472, 5260, 5280, 5300, 5320,'
    staged[channels.name] = dest / channels.name
    staged[channels.name].write_text(_replace_once(channels.read_text(), original,
                                                    original + '\n    ' + extra, channels.name))

    # 3. Ace6tWifiNet.cpp (exact basename required for late_object init symbol)
    net_src = ace / 'Ace6tWifiNet.cpp'
    net_text = net_src.read_text()
    assert 'deviceTreeHead' not in net_text, 'unexpected deviceTreeHead in Ace6tWifiNet.cpp'
    net_dst = dest / 'Ace6tWifiNet.cpp'
    net_dst.write_text(net_text)
    staged['Ace6tWifiNet.cpp'] = net_dst
    sources['Ace6tWifiNet.cpp'] = _sha256(net_src)

    # 4. Ace6tAdsp.cpp (strip 3 deviceTreeHead writes, remove wdt externals, fix 0x4b00000 -> 0x4800000)
    adsp_src = ace / 'Ace6tAdsp.cpp'
    adsp_text = adsp_src.read_text()
    adsp_text = _replace_once(
        adsp_text,
        'extern uint64_t ace6t_wdt_start, ace6t_wdt_window;\n',
        '',
        'Ace6tAdsp wdt extern',
    )
    adsp_text = _replace_once(
        adsp_text,
        '''    // Persist even if the watchdog sampler cannot run after PAS or a DSP fatal.
    if (PE_state.deviceTreeHead) {
        const auto record = reinterpret_cast<volatile uint32_t *>(
            reinterpret_cast<uintptr_t>(PE_state.deviceTreeHead) - 0x800 + 896);
        copyStartup(record);
    }
''',
        '',
        'Ace6tAdsp startupPhase deviceTreeHead',
    )
    adsp_text = _replace_once(
        adsp_text,
        '''    if (PE_state.deviceTreeHead) {
        const auto record = reinterpret_cast<volatile uint32_t *>(
            reinterpret_cast<uintptr_t>(PE_state.deviceTreeHead) - 0x800 + 896);
        copyStartup(record);
    }
''',
        '',
        'Ace6tAdsp pcmTrace deviceTreeHead',
    )
    adsp_text = _replace_once(
        adsp_text,
        '''    if (!PE_state.deviceTreeHead) return;
    auto *record = reinterpret_cast<volatile uint32_t *>(
        reinterpret_cast<uintptr_t>(PE_state.deviceTreeHead) - 0x800 + 864);
    record[field] = value;
    __asm__ volatile("dc cvac, %0\\n dsb sy" :: "r"(record + field) : "memory");
''',
        '    (void)field;\n    (void)value;\n',
        'Ace6tAdsp rpcTrace deviceTreeHead',
    )
    adsp_text = _replace_once(
        adsp_text,
        '''            const bool playing = !ace6t_wdt_window || ace6t_wdt_window == UINT64_MAX ||
                now - ace6t_wdt_start + drain < ace6t_wdt_window;''',
        '            const bool playing = true;\n            (void)drain;',
        'Ace6tAdsp playing guard',
    )
    adsp_text = _replace_once(
        adsp_text,
        'bootImage(scm, kPasAdsp, "adsp", 0x9f100000, 0x4b00000, adspMetadata)',
        'bootImage(scm, kPasAdsp, "adsp", 0x9f100000, 0x4800000, adspMetadata)',
        'Ace6tAdsp PAS region size',
    )
    assert 'deviceTreeHead' not in adsp_text, 'leftover deviceTreeHead in Ace6tAdsp.cpp'
    assert 'ace6t_wdt_' not in adsp_text, 'leftover ace6t_wdt_ in Ace6tAdsp.cpp'
    assert '0x4b00000' not in adsp_text and '0x4800000' in adsp_text, 'ADSP size mismatch'
    adsp_dst = dest / 'Ace6tAdsp.cpp'
    adsp_dst.write_text(adsp_text)
    staged['Ace6tAdsp.cpp'] = adsp_dst
    sources['Ace6tAdsp.cpp'] = _sha256(adsp_src)

    # 5. Ace6tAudioService.cpp (whitelist coreaudiod; exact basename for late_object init symbol)
    audio_src = ace / 'Ace6tAudioService.cpp'
    audio_text = audio_src.read_text()
    audio_text = _replace_once(
        audio_text,
        '"audiomxd,mediaserverd"',
        '"audiomxd,mediaserverd,coreaudiod"',
        'Ace6tAudioService sandbox grant',
    )
    assert 'deviceTreeHead' not in audio_text, 'unexpected deviceTreeHead in Ace6tAudioService.cpp'
    audio_dst = dest / 'Ace6tAudioService.cpp'
    audio_dst.write_text(audio_text)
    staged['Ace6tAudioService.cpp'] = audio_dst
    sources['Ace6tAudioService.cpp'] = _sha256(audio_src)

    adsp_dir = ace / 'Adsp'
    found_c = tuple(p.name for p in sorted(adsp_dir.glob('*.c')))
    assert found_c == ADSP_C_FILES, f'unexpected Adsp/*.c list: {found_c}'
    for name in ADSP_C_FILES:
        sources['Adsp/' + name] = _sha256(adsp_dir / name)

    # Nuwa's Apple80211 layouts and scan parser, built against XNU's libkern.
    root = Path(os.environ.get('PLR_PROJECT_ROOT', Path(__file__).resolve().parents[3]))
    nuwa = root / 'work/ios18/nuwa/package'
    for name in ('WifiScan.h', 'WifiScanResult.h'):
        header = nuwa / name
        sources['nuwa/' + name] = _sha256(header)
        staged[name] = dest / name
        staged[name].write_text(_replace_once(header.read_text(), '#include <string.h>',
                                              '#include <libkern/libkern.h>', name))
    patch = root / 'port-full74/device/patches/plr-peripherals-22g100.patch'
    subprocess.run(['patch', '-p1', '--batch', '--fuzz=0', '-i', str(patch)],
                   cwd=dest, stdin=subprocess.DEVNULL, check=True)
    assert 'native_legacy_retired_frames >= 15' not in wifi_dst.read_text()
    assert 'native_legacy_retired_frames < 15' not in adsp_dst.read_text()
    assert 'copyStartup(' in adsp_text
    from plr_motion import stage_motion
    sources.update(stage_motion(dest))
    staged.update({p.name: p for g in ('PlrMotion*', 'QcomQrtr.*') for p in dest.glob(g)})
    # Ensure exact staged output SHAs are recorded.
    adapted = {name: _sha256(path) for name, path in sorted(staged.items())}
    return dict(
        pin=ACE_PIN,
        adsp_c=list(ADSP_C_FILES),
        sources=sources,
        adapted=adapted,
    )


def build_peripherals(a, ace: Path) -> dict:
    """Stage and compile peripheral sources into BoardArchive `a`."""
    from plr_build import tree

    dest = a.out / 'plr-peripherals'
    if dest.exists():
        shutil.rmtree(dest)
    meta = stage_peripherals(ace, dest)
    from plr_motion import build_motion
    build_motion(a, dest)

    # Do NOT recompile ArmSmmu4KContext.c or Sm8750Scm.c (already in PlrTouch / plr_a829).
    for name in ADSP_C_FILES:
        recipe = 'bsd/DEVELOPMENT/bind_subr.o.json' if name == 'AdspFirmware.c' else None
        a.compile(ace / 'Adsp' / name, recipe=recipe)

    corecrypto_inc = tree / 'build/corecrypto-2023/include'
    a.compile(dest / 'Ace6tPmicPower.cpp')
    a.compile(dest / 'Ace6tAdsp.cpp')
    a.compile(dest / 'Ace6tAudioService.cpp', late=True)
    a.compile(dest / 'Ace6tWifiProbe.cpp', extra=['-I' + str(corecrypto_inc)])
    a.compile(dest / 'Ace6tWifiNet.cpp', late=True)
    return meta


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--stage-only', type=Path, required=True,
                        help='Stage and validate adapted sources into DIR without compiling')
    parser.add_argument('--ace', type=Path, default=None,
                        help='Path to UniXNU-ace6t-ios27/board/package')
    args = parser.parse_args()

    repo_root = Path(__file__).resolve().parents[3]
    ace = args.ace or (repo_root / 'work/board/pinned/UniXNU-ace6t-ios27/board/package')
    meta = stage_peripherals(ace, args.stage_only)
    print(f"Staged {len(meta['adapted'])} adapted sources + verified {len(meta['adsp_c'])} Adsp/*.c inputs into {args.stage_only}")
    for name, digest in meta['adapted'].items():
        print(f'  {name}: {digest}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
