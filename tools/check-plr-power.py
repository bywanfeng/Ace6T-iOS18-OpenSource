#!/usr/bin/env python3
"""Audit one full74 image, its actual gauge readings and the 22G100 OS resources offline."""
import argparse
from datetime import datetime, timezone
import json
from pathlib import Path
import plistlib
import re
import runpy
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'port-full74/device/scripts'))
from plr_apfs_ro import APFSVolume

archive = runpy.run_path(str(Path(__file__).with_name('check-plr-cellular.py')))
KEYS = ('AppleRawExternalConnected', 'NominalChargeCapacity')
PROCESSES = ('powerd', 'PerfPowerServices', 'PerfPowerServicesExtended', 'powerlogHelperd',
             'batteryintelligenced', 'powerdatad', 'Preferences', 'iconservicesagent')


def donor_resources():
    vol = APFSVolume(str(ROOT / 'packages/d74ap/ipsw/22G100/OS.raw.dmg'))

    def read(path):
        item = vol.lookup(path)
        if not item:
            raise ValueError(f'missing donor resource {path}')
        return vol.read_file(item[0])

    try:
        base = '/Applications/Preferences.app/'
        icon = plistlib.loads(read(base + 'Info.plist'))['CFBundleIcons']['CFBundlePrimaryIcon']
        png = read(base + 'AppIcon60x60@2x.png')
        car = read(base + 'Assets.car')
        usage = read('/System/Library/PreferenceBundles/BatteryUsageUI.bundle/BatteryUsageUI')
        daemon = read('/System/Library/CoreServices/powerd.bundle/powerd')
        return {
            'settings_icon_declared': 'AppIcon60x60' in icon['CFBundleIconFiles'],
            'settings_icon_png_bytes': len(png) if png.startswith(b'\x89PNG\r\n\x1a\n') else 0,
            'settings_assets_bytes': len(car) if car.startswith(b'BOMStore') else 0,
            'settings_in_staged_apps': bool(vol.lookup('/private/var/staged_system_apps/Preferences.app')),
            'battery_usage_ui_strings': [key for key in ('PowerLog.framework/PowerLog',
                'BatteryQueryForResponderService', 'error querying battery data') if key.encode() in usage],
            'powerd_property_strings': [key for key in KEYS if key.encode() in daemon],
        }
    finally:
        vol.close()


def readings(raw):
    rows = raw.split(b'\n')
    samples, mismatches, errors, cpu, high, times, denied = [], [], [], [], [], [], []
    for line_no, line in enumerate(rows, 1):
        if b'PLR battery n=' in line:
            fields = {k.decode(): int(v) for k, v in re.findall(rb'\b([a-z]+)=(-?\d+)', line)}
            if not {'n', 'soc', 'remaining', 'full', 'ext', 'pmic'} <= fields.keys():
                errors.append(line_no)
                continue
            samples.append(fields)
            if 'ncc' in fields and (fields['ncc'] != fields['full'] or
                    fields.get('rawext') != (fields['ext'] if fields['pmic'] else -1)):
                mismatches.append(line_no)
        if b'PLR battery read failed' in line:
            errors.append(line_no)
        if b'process PerfPowerService' in line:
            if b'caught burning CPU' in line:
                cpu.append(line_no)
            if b'high watermark' in line:
                high.append(line_no)
        if b'failed to record foreground application' in line:
            denied.append(line_no)
        ts = re.search(rb'PLR time T\d+ .*? utc=(\d+)\.', line)
        if ts:
            times.append(int(ts[1]))
    return {
        'printed_samples': len(samples),
        'last_counter': samples[-1]['n'] if samples else None,
        'soc_percent_observed': sorted({r['soc'] for r in samples}),
        'remaining_mah_observed': [r['remaining'] for r in samples],
        'readback_samples': sum('ncc' in r and 'rawext' in r for r in samples),
        'readback_mismatch_lines': mismatches,
        'read_error_or_truncated_lines': errors,
        'perfpower_hot_thread_lines': cpu,
        'perfpower_high_thread_count_lines': high,
        'failed_foreground_record_count': len(denied),
        'first_guest_utc': datetime.fromtimestamp(times[0], timezone.utc).isoformat() if times else None,
    }


def inspect(token):
    # Verify the boot chain and the submit/capture receipts before reporting any logs.
    boot = archive['inspect'](token)['boot']
    folder = archive['OUT'] / boot
    info = archive['read_json'](folder / 'boot.json')
    data = archive['read_payload'](folder, info)
    files = archive['addon'](data['kernel.macho.gpuaddon'])
    jobs = plistlib.loads(files['xpc/launchd.plist'])['LaunchDaemons']
    configured = files.get('etc/logdump/processes.txt', b'').decode().splitlines()
    report = {
        'boot': boot, 'image_sha256': info['image_sha256'],
        'kernel_readback_format_present': b'ncc=%u rawext=%d' in data['kernel.macho'],
        'logdump_configured': [p for p in PROCESSES if p in configured],
        'powerlog_service_labels': sorted(job['Label'] for job in jobs.values() if
            'com.apple.powerlogd.XPCService.xpc' in job.get('MachServices', {})),
        'iconservices_ci': {k: v for k, v in jobs[
            '/System/Library/LaunchDaemons/com.apple.iconservices.iconservicesagent.plist'
        ].get('EnvironmentVariables', {}).items() if k.startswith('CI_ENABLE_')},
        'donor_22G100': donor_resources(),
        'observed': None,
        'hardware_status': {'battery_chart': 'unverified', 'settings_icon': 'unverified'},
    }
    if (folder / 'xnu.log').is_file():
        report['observed'] = readings((folder / 'xnu.log').read_bytes())
        report['observed']['host_capture_started'] = archive['read_json'](folder / 'xnu-usb.json')['started']
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('boot', help='full74 boot nonce, pending, staged, or touch-staged')
    print(json.dumps(inspect(parser.parse_args().boot), indent=2))
