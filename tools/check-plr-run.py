#!/usr/bin/env python3
"""Compare a PLR110 full74 archive with R56+ using only correlated device logs.

Never opens a device. Counts are observations, not functional acceptance.
No log duplication between xnu.log and its time-stamped live.log mirror.
"""
import argparse
from collections import Counter
import json
from pathlib import Path
import re
import runpy
import statistics

CELL = runpy.run_path(str(Path(__file__).with_name('check-plr-cellular.py')))
TARGETS = ('SpringBoard', 'backboardd', 'Preferences', 'Measure', 'Compass', 'arkitd',
           'Camera', 'cameracaptured', 'VoiceMemos', 'audiomxd', 'mediaserverd', 'wifid',
           'MobilePhone', 'CommCenter', 'iconservicesagent', 'PerfPowerServices',
           'PerfPowerServicesExtended', 'fuxi-logdump', 'ace6t-wifi-dhcp', 'configd')
TIME = re.compile(r'^(\d\d):(\d\d):(\d\d\.\d+)\s+XNU\s+(.*)$')
EXIT = re.compile(r'PLR exit request (\d+) (\S+) wait-status=([a-f0-9]+)')
COPY = re.compile(r'PLR copy F(\d+) .*?prep_us=(\d+) copy_us=(\d+) total_us=(\d+) a829=(\d+)')
MARKERS = {
    'addon_clean_unpack': r'PLR addon unpack .*failed=0 err=0',
    'logdump_stream': r'FXLOG stream open',
    'logdump_throttle_reports': r'critical lines throttled',
    'gpu_scale_only_marker': r'PLR A829 frame=\d+ completed',
    'gpu_submit_sample': r'ACE6T_GPU submit #\d+ proc=',
    'backboardd_submit_sample': r'ACE6T_GPU submit #\d+ proc=backboardd\b',
    'gpu_error_lines': r'ACE6T_GPU method=\d+ error=',
    'gpu_pixel_mismatch': r'PLR A829 fallback pixel mismatch',
    'ui_sigbus': r'PLR exit request \d+ backboardd wait-status=(?:8)?a\b',
    'ui_abort': r'PLR exit request \d+ SpringBoard wait-status=(?:8)?6\b',
    'wifid_service_missing': r'com\.apple\.wifid\.watchdog .*Unknown service name',
    'wifi_worker': r'Ace6t WPSS start stage=',
    'wifi_published': r'Apple80211 station published as en\d+',
    'wifi_named': r'network naming command=\d+ matched en\d+',
    'wifi_nonempty_scan': r'Wi-Fi scan count=[1-9]\d* status=0\b',
    'wifi_associated': r'Wi-Fi station linked generation=',
    'wifi_dhcp_ack_observed': r'Wi-Fi DHCP phase=f\b',
    'wifi_ipv4_with_dora': r'Wi-Fi: BSD IPv4 ready .*dhcpTrace=f\b',
    'wifi_dhcp_lease': r'ace6t-wifi-dhcp\[\d+\] station=en\d+ config=0 link=1 ipv4=1 lease=1\b',
    'panel_command': r'PLR backlight DCS51 dbv=',
    'settings_asset': r'PLR asset /Applications/Preferences\.app/Assets\.car rc=0\b',
    'battery_sample': r'PLR battery n=',
    'power_cpu_warning': r'PerfPowerService\S* .*caught burning CPU',
    'speaker_amp_probe': r'ACE6T_ADSP amplifier probe mode=6 status=0\b',
    'speaker_hal_samples': r'PLR audio HAL .*signal=[1-9]',
    'camera_service': r'PLR camera AppleH13CamIn published',
    'camera_factory': r'FXLOG .*plr-camera-hal',
    'torch_idle_read': r'PLR torch PM8550 APID=\d+ idle=1',
    'motion_sns': r'PLR motion SNS service=400',
    'motion_driver': r'PLR motion \S+ HID driver=1 rc=0(?:x0)?\s',
}


def intervals(live, pids):
    previous, dates, rollover = -1, {}, 0
    for row in live.splitlines():
        when = TIME.match(row)
        if not when:
            continue
        h, m, sec, text = when.groups()
        t = int(h)*3600 + int(m)*60 + float(sec)
        if previous - t > 43200:
            rollover += 86400
        previous = t
        fault = EXIT.search(text)
        if fault and fault[2]=='backboardd' and (int(fault[3], 16)&127)==10 and fault[1] in pids:
            dates.setdefault(fault[1], t+rollover)
    values = list(dates.values())
    return [round(b-a,3) for a,b in zip(values,values[1:]) if b>=a]


def stats(values):
    if not values:
        return None
    return dict(n=len(values), minimum=min(values), median=round(statistics.median(values),3), maximum=max(values))


def summarize(xnu, live):
    tally = {k: len(re.findall(v,xnu)) for k,v in MARKERS.items()}
    faults, pids = Counter(), set()
    for pid, name, status in EXIT.findall(xnu):
        sig = int(status,16)&127
        if name in TARGETS and sig in (4,5,6,8,10,11,12):
            faults[f'{name} sig={sig}'] += 1
            if name=='backboardd' and sig==10:
                pids.add(pid)
    copies = [[int(v) for v in row] for row in COPY.findall(xnu)]
    fx = Counter(name for name in re.findall(r'\bFXLOG\s+\d+\.\d+ (\S+?)\[\d+\]',xnu) if name in TARGETS)
    pcs = [(int(pc,16)-int(slide,16)) for pc,slide in
           re.findall(r'PLR backboardd BUS n=\d+ pid=\d+ pc=([0-9a-f]+) cacheSlide=([0-9a-f]+)',xnu)]
    if not pcs:
        pcs = [int(pc,16)-int(slide,16) for slide,pc in
               re.findall(r'PLR backboardd pid=\d+ sig=10 base=\w+ cacheSlide=([0-9a-f]+)\s+PC ([0-9a-f]+)',xnu)]
    return dict(observations=tally, fatal_signals=dict(faults),
                backboardd_intervals_s=stats(intervals(live,pids)), backboardd_pc_samples=dict(Counter(map(hex,pcs))),
                copy_samples_us={k:stats([v[j] for v in copies]) for j,k in enumerate(['frame','prep','copy','total']) if j},
                frame_numbers=[v[0] for v in copies], fxlog_lines_for_target_processes=dict(fx))


def audit(token):
    cellular = CELL['inspect'](token)
    folder = CELL['OUT']/cellular['boot']
    meta = json.loads((folder/'boot.json').read_bytes())
    result = dict(boot=meta['nonce'], image=meta['image_sha256'], static=cellular['static'],
                  addon=meta['payload'].get('gpuaddon_checks'), hardware_acceptance='unverified')
    if 'xnu.log' not in cellular['archive_logs']:
        result.update(capture='absent', runtime=None)
    else:
        xnu = (folder/'xnu.log').read_text(errors='replace')
        live = (folder/'live.log').read_text(errors='replace') if (folder/'live.log').is_file() else ''
        result.update(capture='correlated', runtime=summarize(xnu,live))
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('boots', nargs='*', default=['pending','touch-staged'])
    args = parser.parse_args()
    print(json.dumps([audit(token) for token in args.boots], indent=2))
