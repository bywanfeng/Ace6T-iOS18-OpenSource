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

    # 1. Sample MPSS metadata from the existing AP mapping. Use a private
    # class name so other Ace6tSmemBus users retain exactly their own ABI.
    observer = Path(__file__).resolve().parents[1] / 'package/PlrMpssSnapshot.hpp'
    if not observer.is_file():
        observer = Path(os.environ['PLR_PROJECT_ROOT']) / 'port-full74/device/package' / observer.name
    for name in (observer.name, 'PlrSmemPeers.hpp', 'PlrMpssSchedule.hpp', 'PlrMpssProtocol.hpp',
                 'PlrModemRuntime.hpp', 'PlrModemRuntime.cpp'):
        src = observer.parent / name
        staged[name] = dest / name
        shutil.copyfile(src, staged[name])
        sources[name] = _sha256(src)
    # Inclusion is a build option only. No boot argument enables the worker.
    include_client = os.environ.get('PLR_MPSS_CLIENT', '0')
    if include_client not in ('0', '1'):
        raise ValueError('bad PLR_MPSS_CLIENT setting')
    if include_client == '1':
        import runpy
        root = Path(os.environ.get('PLR_PROJECT_ROOT', Path(__file__).resolve().parents[3]))
        device = root / 'port-full74/device'
        imports = Path(os.environ.get('PLR_PONG_DIR', root/'work/r58-scratch/bridge/sources/pong'))
        pong = runpy.run_path(str(device/'scripts/plr_mpss_pong.py'))
        wire = runpy.run_path(str(device/'scripts/plr_mpss_link.py'))
        for name in ('PlrMpssLink.hpp','PlrMpssQmux.hpp','PlrMpssOwner.hpp','PlrMpssClient.cpp',
                     'PlrMpssWorker.hpp','PlrMpssWorker.cpp',
                     'PlrMpssPong.hpp','PlrMpssTftp.hpp','PlrMcfgReadOnly.hpp',
                     'PlrRmtfsQmi.hpp','PlrRmtfsQrtr.hpp','PlrRmtfsRam.hpp'):
            src = device/'package'/name
            staged[name] = dest/name
            shutil.copyfile(src, staged[name])
            sources[name] = _sha256(src)
        wire['stage'](root, dest)
        pong['stage'](imports, dest)
        for name in ('PlrMpssGlink.c','PlrMpssGlink.h','PongModemQrtr.cpp','PongModemQrtr.h'):
            staged[name] = dest/name
        sources.update(pong['PINS'])
        notice = root/'docs/R59-Pong-LICENSE.txt'
        if _sha256(notice) != '5b1d3d911103cb0f41641ec0964c5ac1f7e229f57aa072b6ac38bae913a1307b':
            raise ValueError('unexpected Pong license')
        shutil.copyfile(notice, dest/notice.name)
        staged[notice.name] = dest/notice.name
    bus = ace / 'Ace6tSmemBus.h'
    sources[bus.name] = _sha256(bus)
    header = bus.read_text().replace('Ace6tSmemBus', 'PlrPmicSmemBus')
    header = _replace_once(header, 'public:\n    int open(uint16_t remoteHost)', """public:
    unsigned observeMpss(plrmpss::MpssSchedule &schedule, uint64_t ms) const {
        const auto o = plrmpss::smem::snapshot(memory.bytes, kSmemSize);
        const auto d = schedule.record(ms, o);
        // This worker is the sole runtime writer. Sampling and log emission
        // have different deadlines even when the report budget is exhausted.
        plrmpss::sampleRuntime(o);
        const unsigned delay = plrmpss::runtime().observationDelay(d.waitMs);
        if (!d.emit) return delay;
        const unsigned sample = d.sample;
        const auto peers = plrmpss::peers::observe(memory.bytes, kSmemSize, o);
        IOLog("PLR peers v1 sample=%u ref=%u adsp=%u aitems=%u wpss=%u witems=%u\\n",
              sample, peers.ref, peers.adsp, peers.aitems, peers.wpss, peers.witems);
        if (sample >= 10) {
            IOLog("PLR radio v3 sample=%u elapsed_s=%u changed=%u auth=%u ready=%u port_errno=%d\\n",
                  sample, d.elapsed, d.changed, static_cast<unsigned>(pong_modem_is_powered()),
                  static_cast<unsigned>(pong_modem_is_ready()), pong_modem_data_port_status());
            IOLog("PLR MPSS v2 sample=%u elapsed_s=%u changed=%u result=%u items=%u state=%u restart=%u\\n",
                  sample, d.elapsed, d.changed, static_cast<unsigned>(o.result), o.items, o.state, o.restart);
            return delay;
        }
        IOLog("PLR radio v2 sample=%u auth=%u ready=%u port_errno=%d\\n",
              sample, static_cast<unsigned>(pong_modem_is_powered()),
              static_cast<unsigned>(pong_modem_is_ready()), pong_modem_data_port_status());
        IOLog("PLR MPSS v1 sample=%u result=%u items=%u state=%u restart=%u\\n",
              sample, static_cast<unsigned>(o.result), o.items, o.state, o.restart);
        return delay;
    }

    int open(uint16_t remoteHost)""", 'PMIC read-only observer')
    if include_client == '1':
        header = 'extern "C" unsigned plr59_owner_bytes();\n' + header
        header = _replace_once(header, '        const unsigned sample = d.sample;',
                               '        const unsigned sample = d.sample;\n'
                               '        if (!sample) IOLog("PLR radio worker_bytes=%u auto_start=0\\n", plr59_owner_bytes());',
                               'client build marker')
    staged['PlrPmicSmemBus.h'] = dest / 'PlrPmicSmemBus.h'
    staged['PlrPmicSmemBus.h'].write_text('#include "PlrModemRuntime.hpp"\n'
                                         '#include "PlrMpssSchedule.hpp"\n'
                                         '#include "PlrSmemPeers.hpp"\n' + header)
    pmic_src = ace / 'Ace6tPmicPower.cpp'
    pmic_text = pmic_src.read_text()
    assert 'deviceTreeHead' not in pmic_text, 'unexpected deviceTreeHead in Ace6tPmicPower.cpp'
    pmic_text = _replace_once(pmic_text, '#include "Ace6tSmemBus.h"', '#include "PlrPmicSmemBus.h"', 'PMIC header')
    pmic_text = _replace_once(pmic_text, '    Ace6tSmemBus bus;', '    PlrPmicSmemBus bus;', 'PMIC bus')
    if include_client == '1':
        # The PMIC remains the sole Runtime writer. This just registers its
        # consumer thread. No boot argument or startup hook posts a grant.
        pmic_text = '''#define PLR_PMIC_MPSS_SERIAL 1
extern "C" bool plr61_mpss_enter();
extern "C" bool plr61_mpss_pump();
extern "C" bool plr61_mpss_leave();
''' + pmic_text
    pmic_text = _replace_once(pmic_text, '    int status = bus.open(kSoccpHost);', """    int status = bus.open(kSoccpHost);
#if defined(PLR_PMIC_MPSS_SERIAL)
    struct MpssScope {
        bool acquired = plr61_mpss_enter();
        ~MpssScope() { if (acquired) (void)plr61_mpss_leave(); }
    } scope;
    bool monitorMpss = scope.acquired;
#else
    constexpr bool monitorMpss = true;
#endif
    plrmpss::MpssSchedule mpssSchedule{};
    const uint64_t mpssStart = mach_absolute_time();
    auto &observedRuntime = plrmpss::runtime();
    uint64_t nextSample = monitorMpss ? deadlineMs(bus.observeMpss(mpssSchedule, 0)) : 0;
    unsigned observedGeneration = monitorMpss && observedRuntime.needsObservation() ? observedRuntime.generation() : 0;""", 'initial MPSS observation')
    pmic_text = _replace_once(pmic_text, '        bus.pollGlink(link);', """        bus.pollGlink(link);
        if (monitorMpss && ((nextSample && mach_absolute_time() >= nextSample) ||
            (observedRuntime.needsObservation() && observedGeneration != observedRuntime.generation()))) {
            uint64_t elapsedNs;
            absolutetime_to_nanoseconds(mach_absolute_time() - mpssStart, &elapsedNs);
            const unsigned delay = bus.observeMpss(mpssSchedule, elapsedNs / 1000000);
            observedGeneration = observedRuntime.needsObservation() ? observedRuntime.generation() : 0;
            nextSample = delay ? deadlineMs(delay) : 0;
        }
#if defined(PLR_PMIC_MPSS_SERIAL)
        if (monitorMpss && !link.broken && !plr61_mpss_pump()) monitorMpss = false;
#endif""", 'bounded MPSS observations')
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
    # Apply the Wi-Fi adapter to the exact 22G100 ioctl ABI after the patch.
    import runpy
    adapter = root / 'port-full74/device/scripts/plr_wifi.py'
    wifi = runpy.run_path(str(adapter))
    for target, fn in ((net_dst, 'adapt'), (wifi_dst, 'adapt_probe'),
                       (staged[channels.name], 'adapt_header')):
        target.write_text(wifi[fn](target.read_text()))
    sources[adapter.name] = _sha256(adapter)
    join_adapter = adapter.with_name('plr_join.py')
    wifi_dst.write_text(runpy.run_path(str(join_adapter))['adapt'](wifi_dst.read_text()))
    sources[join_adapter.name] = _sha256(join_adapter)
    assert 'native_legacy_retired_frames >= 15' not in wifi_dst.read_text()
    assert 'native_legacy_retired_frames < 15' not in adsp_dst.read_text()
    assert 'copyStartup(' in adsp_text
    from plr_motion import stage_motion
    sources.update(stage_motion(dest))
    staged.update({p.name: p for g in ('PlrMotion*', 'QcomQrtr.*') for p in dest.glob(g)})
    # Apply after motion so the single ADSP GLINK owner, APM and WPSS ordering
    # remain unchanged. No runtime option enables audio DMA in this profile.
    audio_adapter = root / 'port-full74/device/scripts/plr_audio.py'
    audio = runpy.run_path(str(audio_adapter))
    adsp_dst.write_text(audio['adapt'](adsp_dst.read_text()))
    audio_dst.write_text(audio['adapt_service'](audio_dst.read_text()))
    sources[audio_adapter.name] = _sha256(audio_adapter)
    # Keep the cold probe and every other bus user at the pinned timing.
    # One 2-byte read takes 45 SCL periods plus start/stop. At the old
    # 18 us/bit the 12 independent health reads alone exceed 10 ms. The
    # exclusive audio worker uses standard mode, high >=4 us, low >=6 us.
    bus = ace / 'Ace6tGpioI2c.h'
    io = bus.read_text()
    if io.count('kHalfPeriodUs = 8;') != 1 or 'IODelay(2);' not in io:
        raise ValueError('Review TFA I2C timings')
    stage_bus = dest / 'PlrTfaI2c.h'
    stage_bus.write_text(io.replace('kHalfPeriodUs = 8;', 'kHalfPeriodUs = 4;')
                        .replace('Ace6tI2c', 'PlrTfaI2c'))
    staged[stage_bus.name] = stage_bus
    sources[bus.name] = _sha256(bus)
    for name in ('PlrAudioDiagnostic.hpp', 'PlrAudioPcm.hpp', 'PlrAudioRoute.hpp',
                 'PlrAudioLease.h', 'PlrAudioControl.hpp', 'PlrAudioRuntime.hpp', 'PlrAudioIntent.inc',
                 'PlrAdspGrant.hpp', 'PlrAdspRpc.hpp', 'PlrAdspTransport.hpp',
                 'PlrAdspDma.hpp', 'PlrAdspDmaXnu.cpp', 'PlrAdspPermit.hpp', 'PlrAdspPermitXnu.cpp',
                 'PlrSpeakerProtection.hpp', 'PlrPlayback.hpp',
                 'PlrTfaPair.hpp', 'PlrTfaBoard.hpp', 'PlrTfaBoard.cpp'):
        src = root / 'port-full74/device/package' / name
        staged[name] = dest / name
        shutil.copyfile(src, staged[name])
        sources[name] = _sha256(src)
    for name in ('Ace6tAudioAbi.h', 'Adsp/Ace6tSpeakerGraphs.h', 'Adsp/Ace6tSpeakerProtection.h'):
        sources[name] = _sha256(ace / name)
    # Add one control-only primitive to this owner's pinned transport. The
    # separate MPSS transport and all shared GLINK structures stay unchanged.
    glink = ace / 'Adsp/QcomGlink.c'
    if _sha256(glink) != 'b58255d47f1bc460d0aef2ac20a1ce0109d7e428f618414a7f806d1d278f070c':
        raise ValueError('unexpected GLINK transport')
    sources['Adsp/QcomGlink.h'] = _sha256(glink.with_suffix('.h'))
    if sources['Adsp/QcomGlink.h'] != 'e0e79c5a5c82ec92f89e5c383d3db38d1b15a4ad62d3f8e038554eed6209451e':
        raise ValueError('unexpected GLINK ABI')
    staged[glink.name] = dest / glink.name
    staged[glink.name].write_text(_replace_once(glink.read_text(), '#include "QcomGlink.h"',
        '#include "Adsp/QcomGlink.h"', 'ADSP GLINK') + '\n#include "PlrAudioIntent.inc"\n')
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
        a.compile(dest / name if name == 'QcomGlink.c' else ace / 'Adsp' / name, recipe=recipe)

    corecrypto_inc = tree / 'build/corecrypto-2023/include'
    a.compile(dest / 'PlrModemRuntime.cpp', extra=['-mgeneral-regs-only'])
    if 'PlrMpssClient.cpp' in meta['adapted']:
        for name in ('PongModemQrtr.cpp','PlrMpssClient.cpp','PlrMpssWorker.cpp'):
            a.compile(dest / name, extra=['-mgeneral-regs-only','-Werror'])
    a.compile(dest / 'Ace6tPmicPower.cpp')
    a.compile(dest / 'Ace6tAdsp.cpp')
    a.compile(dest / 'PlrAdspDmaXnu.cpp', extra=['-mgeneral-regs-only'])
    a.compile(dest / 'PlrAdspPermitXnu.cpp', extra=['-mgeneral-regs-only'])
    a.compile(dest / 'PlrTfaBoard.cpp', extra=['-mgeneral-regs-only'])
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
