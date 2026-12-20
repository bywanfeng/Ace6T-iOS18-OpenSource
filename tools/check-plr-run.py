#!/usr/bin/env python3
"""Compare a PLR110 full74 archive with R56+ using only correlated device logs.

Never opens a device. Counts are observations, not functional acceptance.
No log duplication between xnu.log and its time-stamped live.log mirror.
"""
import argparse
from collections import Counter
from contextlib import nullcontext
import json
import os
from pathlib import Path
import re
import runpy
import stat
import statistics

VIEW = runpy.run_path(str(Path(__file__).with_name('watch-ios-log.py')))
_TRAP_PATH = VIEW['FULL'] / 'plrtrap.py'
_TRAP = runpy.run_path(str(_TRAP_PATH)) if _TRAP_PATH.is_file() else None
MAX_SAMPLES = 65536

TARGETS = ('SpringBoard', 'backboardd', 'Preferences', 'Measure', 'Compass', 'arkitd',
           'Camera', 'cameracaptured', 'VoiceMemos', 'audiomxd', 'mediaserverd', 'wifid',
           'MobilePhone', 'CommCenter', 'iconservicesagent', 'PerfPowerServices',
           'PerfPowerServicesExtended', 'fuxi-logdump', 'ace6t-wifi-dhcp', 'configd')
TIME = re.compile(rb'([01][0-9]|2[0-3]):([0-5][0-9]):([0-5][0-9]\.[0-9]{1,9})[ \t]+XNU[ \t]+')
EXIT = re.compile(r'PLR exit request ([0-9]{1,10}) (\S{1,255}) wait-status=([a-f0-9]{1,8})')
COPY = re.compile(r'PLR copy F([0-9]{1,20}) .*?prep_us=([0-9]{1,20}) copy_us=([0-9]{1,20}) total_us=([0-9]{1,20}) a829=([0-9]{1,10})\b')
MARKERS = {
    'addon_clean_unpack': r'PLR addon unpack .*failed=0 err=0',
    'gpu_scale_only_marker': r'PLR A829 frame=\d+ completed',
    'gpu_submit_sample': r'ACE6T_GPU submit #\d+ proc=',
    'backboardd_submit_sample': r'ACE6T_GPU submit #\d+ proc=backboardd\b',
    'gpu_error_lines': r'ACE6T_GPU method=\d+ error=',
    'gpu_pixel_mismatch': r'PLR A829 fallback pixel mismatch',
    'wifid_service_missing': r'watchdog[^\n]*com\.apple\.wifid\.watchdog .*Unknown service name',
    'wifi_survey': r'Ace6t Wi-Fi survey: SMEM=',
    'wifi_adsp_released': r'ACE6T_ADSP release WPSS stage=',
    'wifi_worker': r'Ace6t WPSS start stage=',
    'wifi_worker_failed': r'Ace6t WPSS worker failed=',
    'wifi_skipped': r'Ace6t WPSS skipped stage=',
    'wifi_boot_failed': r'Ace6t WPSS boot phase=\d+ status=-?[1-9]\d*\b',
    'wifi_net_start_failed': r'Ace6t WPSS network start=-?[1-9]\d*\b',
    'wifi_passive_started': r'Ace6t WPSS passive channels=',
    'wifi_passive_failed': r'Ace6t WPSS passive visited=[a-f0-9]+ permitted=[a-f0-9]+ reason=\d+ result=-?[1-9]\d*\b',
    'wifi_empty_scan': r'(?:Ace6t )?Wi-Fi scan count=0 status=0\b',
    'wifi_scan_failed': r'(?:Ace6t )?Wi-Fi scan count=\d+ status=-?[1-9]\d*\b',
    'wifi_no_station': r'ace6t-wifi-dhcp\[\d+\] station=none\b',
    'wifi_config_failed': r'ace6t-wifi-dhcp\[\d+\] station=en\d+ config=[1-9]\d*\b',
    'wifi_link_no_ipv4': r'ace6t-wifi-dhcp\[\d+\] station=en\d+ config=0 link=1 ipv4=0\b',
    'wifi_published': r'(?:Ace6t Wi-Fi: )?Apple80211 station published as en\d+',
    'wifi_named': r'(?:Ace6t Wi-Fi: )?network naming command=\d+ matched en\d+',
    'wifi_nonempty_scan': r'(?:Ace6t )?Wi-Fi scan count=[1-9]\d* status=0\b',
    'wifi_associated': r'(?:Ace6t )?Wi-Fi station linked generation=',
    'wifi_dhcp_ack_observed': r'(?:Ace6t )?Wi-Fi DHCP phase=f\b',
    'wifi_ipv4_with_dora': r'(?:Ace6t )?Wi-Fi: BSD IPv4 ready .*dhcpTrace=f\b',
    'wifi_dhcp_lease': r'ace6t-wifi-dhcp\[\d+\] station=en\d+ config=0 link=1 ipv4=1 lease=1\b',
    'panel_command': r'PLR backlight DCS51 dbv=',
    'settings_asset': r'PLR asset /Applications/Preferences\.app/Assets\.car rc=0\b',
    'battery_sample': r'PLR battery n=',
    'power_cpu_warning': r'process PerfPowerService\S* .*caught burning CPU',
    'speaker_amp_probe': r'ACE6T_ADSP amplifier probe mode=6 status=0\b',
    'speaker_hal_samples': r'PLR audio HAL .*signal=[1-9]',
    'camera_service': r'PLR camera AppleH13CamIn published',
    'torch_idle_read': r'PLR torch PM8550 APID=\d+ idle=1',
    'motion_sns': r'PLR motion SNS service=400',
    'motion_driver': r'PLR motion \S+ HID driver=1 rc=0(?:x0)?\s',
}


def intervals(live, pids):
    if not pids:
        return []
    previous, dates, rollover = -1, {}, 0
    for raw, damaged in VIEW['physical'](VIEW['file_chunks'](live), require_newline=hasattr(live,'read')):
        if damaged:
            continue
        when = TIME.match(raw)
        if not when:
            continue
        h, m, sec = when.groups()
        t = int(h)*3600 + int(m)*60 + float(sec)
        if previous - t > 43200:
            rollover += 86400
        previous = t
        if not raw.startswith(b'PLR exit request ',when.end()):
            continue
        fault = EXIT.fullmatch(raw[when.end():].decode('utf8','replace'))
        if fault and fault[2]=='backboardd' and (int(fault[3], 16)&127)==10 and fault[1] in pids:
            dates.setdefault(fault[1], t+rollover)
    values = list(dates.values())
    return [round(b-a,3) for a,b in zip(values,values[1:]) if b>=a]


def stats(values):
    if not values:
        return None
    return dict(n=len(values), minimum=min(values), median=round(statistics.median(values),3), maximum=max(values))


MPSS = re.compile(r'PLR MPSS v1 sample=([0-9]) result=([0-9]{1,2}) items=([0-9]{1,2}) '
                  r'state=([0-9]{1,3}) restart=([01])')
LATE = r' sample=([1-9][0-9]) elapsed_s=([0-9]{1,6}) changed=([01]) '
LATE_MPSS = re.compile('PLR MPSS v2' + LATE + r'result=([0-9]{1,2}) items=([0-9]{1,2}) '
                       r'state=([0-9]{1,3}) restart=([01])')
LATE_RADIO = re.compile('PLR radio v3' + LATE + r'auth=([01]) ready=([01]) port_errno=([0-9]{1,3})')
MPSS_STATUS = ('valid', 'bad_window', 'bad_table', 'no_partition', 'bad_partition', 'bad_list',
               'no_inbound', 'bad_inbound', 'no_kernel', 'changed', 'cached_not_scanned')


class ModemObservations:
    """Store only increasing sample numbers from this capture (at most 99 per series)."""
    def __init__(self):
        self.mpss = dict(samples=[],rejected=0,liveness='unverified',authentication='unverified')
        self.radio = dict(worker_bytes=None,observations=[],rejected=0,hardware_acceptance='unverified')

    def add_mpss(self,line):
        rows = self.mpss['samples']
        extra = {}
        if match := MPSS.fullmatch(line):
            sample,status,items,bits,restart = map(int,match.groups())
        elif match := LATE_MPSS.fullmatch(line):
            sample,seconds,change,status,items,bits,restart = map(int,match.groups())
            age = rows[-1].get('elapsed_s',-1) if rows else -1
            if sample>98 or not age<=seconds<=604800:
                return False
            extra = dict(elapsed_s=seconds,changed=bool(change))
        else:
            return False
        if ((rows and sample<=rows[-1]['sample']) or status>=len(MPSS_STATUS) or items>31 or bits & ~0x8f or
                (status and (bits or restart)) or (not status and not items & 2)):
            return False
        row = dict(sample=sample,result=MPSS_STATUS[status],item_mask=items,**extra)
        if not status:
            row.update(fatal_bit=bool(bits & 1), ready_bit=bool(bits & 2), handover_bit=bool(bits & 4),
                       stop_ack_bit=bool(bits & 8), shutdown_ack_bit=bool(bits & 128),
                       restart_done_bit=bool(restart))
        rows.append(row)
        return True

    def add_radio(self,line):
        rows = self.radio['observations']
        marker = re.fullmatch(r'PLR radio worker_bytes=([1-9][0-9]{4,5}) auto_start=0',line)
        if marker and self.radio['worker_bytes'] is None and not rows:
            self.radio['worker_bytes'] = int(marker[1])
            return True
        extra = {}
        if m := re.fullmatch(r'PLR radio v2 sample=([0-9]) auth=([01]) ready=([01]) port_errno=([0-9]{1,3})',line):
            sample,auth,ready,error = map(int,m.groups())
        elif m := LATE_RADIO.fullmatch(line):
            sample,seconds,change,auth,ready,error = map(int,m.groups())
            age = rows[-1].get('elapsed_s',-1) if rows else -1
            if sample>98 or not age<=seconds<=604800:
                return False
            extra = dict(elapsed_s=seconds,changed=bool(change))
        else:
            return False
        if (rows and sample<=rows[-1]['sample']) or ready>auth or error>255 or (not ready and not error):
            return False
        rows.append(dict(sample=sample,auth_receipt=bool(auth),owner_ready=bool(ready),port_errno=error,**extra))
        return True

    def feed(self,line):
        if line.startswith(('PLR MPSS v1 ','PLR MPSS v2 ')) and not self.add_mpss(line):
            self.mpss['rejected']+=1
        elif line.startswith('PLR radio') and not self.add_radio(line):
            self.radio['rejected']+=1


def modem_metadata(text):
    meta = ModemObservations()
    for line,damaged in VIEW['physical'](VIEW['file_chunks'](text)):
        if not damaged:
            meta.feed(line.decode('utf8','replace'))
    return meta


def mpss_metadata(text):
    return modem_metadata(text).mpss


def radio_metadata(text):
    return modem_metadata(text).radio


# Only these target-specific, line-anchored records are user-space evidence.
# An application's message can mention any other marker, including a panic.
DHCP = {k:re.compile(v) for k,v in MARKERS.items() if v.startswith('ace6t-wifi-dhcp')}
KERNEL = {k:re.compile(v) for k,v in MARKERS.items() if k not in DHCP}
STATION = re.compile(r'station=(?:none|en(?:[0-9]|[12][0-9]|3[01])) config=-?[0-9]{1,10} '
                     r'link=(?:-1|0|1) ipv4=(?:-1|0|1) lease=(?:-1|0|1)')
THROTTLE = re.compile(r'FXLOG +(?:[0-9]+[.][0-9]+|\[redacted\][.]000) [(][0-9]+ critical lines throttled[)]')
BUS = re.compile(r'PLR backboardd BUS n=[0-9]+ pid=[0-9]+ pc=([0-9a-f]{1,16}) cacheSlide=([0-9a-f]{1,16})')
OLD_BUS = re.compile(r'PLR backboardd pid=[0-9]+ sig=10 base=\w+ cacheSlide=([0-9a-f]{1,16})')
OLD_PC = re.compile(r'[ \t]+PC ([0-9a-f]{1,16})\b')


def user_evidence(event,tally,fx,ui):
    source = event.proc
    if event.kind=='fxlog':
        if not event.fields:
            if VIEW['OPEN'].fullmatch(event.text.encode('utf8','surrogateescape')):
                tally['logdump_stream']+=1
            elif THROTTLE.fullmatch(event.text):
                tally['logdump_throttle_reports']+=1
            return
        pid,body = event.fields[2],event.fields[3]
        counts = fx
    elif event.kind=='fxui':
        counts = ui
        pid,body = event.fields['pid'],event.text
    else:
        return
    if source in TARGETS:
        counts[source]+=1
    if event.kind=='fxui' and (not event.fields['formatted'] or event.fields['truncated']):
        return
    if 'plr-camera-hal' in body:
        tally['camera_factory']+=1
    if source=='ace6t-wifi-dhcp' and STATION.fullmatch(body):
        for k,v in DHCP.items():
            if v.match(f'{source}[{pid}] {body}'):
                tally[k]+=1


def summarize(xnu,live):
    tally = dict.fromkeys((*MARKERS,'logdump_stream','logdump_throttle_reports','camera_factory',
                           'ui_sigbus','ui_abort','ui_trap'),0)
    faults, pids, copies = Counter(),set(),[]
    pcs, old_pcs, skipped = Counter(),Counter(),Counter()
    fx,ui = Counter(),Counter()
    meta = ModemObservations()
    decoder = VIEW['Decoder']()
    traps = _TRAP['TrapObserver']() if _TRAP else None
    old_slide = None
    def save_pc(into,pc,slide):
        if pc<slide:
            return
        key = hex(pc-slide)
        if key not in into and len(into)>=MAX_SAMPLES:
            skipped['pc']+=1
        else:
            into[key]+=1
    for line,damaged in VIEW['physical'](VIEW['file_chunks'](xnu),require_newline=hasattr(xnu,'read')):
        # Reset the historical two-line PC join on *every* physical line,
        # including intermediate FXUI fragments which produce no message.
        if traps:
            traps.feed(line,damaged=damaged)
        previous,old_slide = old_slide,None
        for event in decoder.feed(line,damaged):
            if event.kind!='kernel':
                user_evidence(event,tally,fx,ui)
                continue
            text=event.text
            if previous is not None and (pc:=OLD_PC.match(text)):
                save_pc(old_pcs,int(pc[1],16),previous)
            if fault:=EXIT.fullmatch(text):
                pid,name,status=fault.groups()
                sig=int(status,16)&127
                if name in TARGETS and sig in (4,5,6,8,10,11,12):
                    faults[f'{name} sig={sig}']+=1
                if name=='backboardd' and sig==10:
                    tally['ui_sigbus']+=1
                    if len(pids)<MAX_SAMPLES:
                        pids.add(pid)
                    elif pid not in pids:
                        skipped['interval_pids']+=1
                if name=='SpringBoard' and sig in (5,6):
                    tally['ui_trap' if sig==5 else 'ui_abort']+=1
            elif m:=BUS.fullmatch(text):
                save_pc(pcs,int(m[1],16),int(m[2],16))
            elif m:=OLD_BUS.fullmatch(text):
                old_slide=int(m[1],16)
            elif m:=COPY.match(text):
                if len(copies)<MAX_SAMPLES:
                    copies.append(tuple(map(int,m.groups())))
                else:
                    skipped['copies']+=1
            elif text.startswith(('PLR MPSS ', 'PLR radio')):
                meta.feed(text)
            else:
                for k,pattern in KERNEL.items():
                    if pattern.match(text):
                        tally[k]+=1
    for _ in decoder.incomplete('end of capture'):
        pass
    return dict(observations=tally,mpss_metadata=meta.mpss,radio=meta.radio,fatal_signals=dict(faults),
                springboard_traps=traps.report() if traps else None,
                backboardd_intervals_s=stats(intervals(live,pids)),backboardd_pc_samples=dict(pcs or old_pcs),
                copy_samples_us={k:stats([v[j] for v in copies]) for j,k in enumerate(['frame','prep','copy','total']) if j},
                frame_numbers=[v[0] for v in copies],fxlog_lines_for_target_processes=dict(fx),
                fxui_messages_for_target_processes=dict(ui),fxui_decoder=dict(decoder.messages.count),
                wire_issues=dict(decoder.issues),sample_limit=MAX_SAMPLES,skipped_samples=dict(skipped))


def archive_snapshot(folder):
    # The cellular checker validates receipts and file digests in its first
    # pass. Reject a replacement or append between that pass and this view.
    snapshot = {}
    for name in ('boot.json','boot.img','boot-result.json','submitted.json',
                 'xnu-usb.json','xnu.log','live.log'):
        try:
            st=(folder/name).lstat()
        except FileNotFoundError:
            continue
        if not stat.S_ISREG(st.st_mode):
            raise ValueError('expected regular archive file')
        snapshot[name]=(st.st_dev,st.st_ino,st.st_size,st.st_mtime_ns,st.st_ctime_ns)
    return snapshot


def archive_open(name,flags):
    return os.open(name, flags | os.O_NOFOLLOW | os.O_NONBLOCK)


def audit(token):
    # Source-only log tests do not require the local XnuPrelink checkout.
    CELL = runpy.run_path(str(Path(__file__).with_name('check-plr-cellular.py')))
    if token in ('pending','touch-staged','staged'):
        token=(CELL['OUT']/token).read_text().strip()
    if not re.fullmatch(r'[0-9a-f]{16}',token):
        raise ValueError('expected full boot nonce')
    folder = CELL['OUT']/token
    before = archive_snapshot(folder)
    cellular = CELL['inspect'](token)
    meta = json.loads((folder/'boot.json').read_bytes())
    result = dict(boot=meta['nonce'], image=meta['image_sha256'], static=cellular['static'],
                  addon=meta['payload'].get('gpuaddon_checks'), hardware_acceptance='unverified')
    if 'xnu.log' not in cellular['archive_logs']:
        result.update(capture='absent', runtime=None)
    else:
        timed = (open(folder/'live.log','rb',opener=archive_open)
                 if 'live.log' in cellular['archive_logs'] else nullcontext(b''))
        with timed as live, open(folder/'xnu.log','rb',opener=archive_open) as xnu:
            runtime = summarize(xnu,live)
        traps = runtime.get('springboard_traps')
        if (traps and traps['samples'] and meta.get('nonce')==token and
                (meta.get('donor'),meta.get('build'))==('D74AP','22G100')):
            try:
                catalog=runpy.run_path(str(VIEW['FULL']/'bootresult.py'))['cache_catalog']()
                _TRAP['annotate'](traps,*catalog)
            except (OSError,ValueError,KeyError,IndexError,TypeError):
                traps['text_mapping']='catalog_unavailable'
        if result['boot'] in ('b4a26500e84d7ca8','da5205508c18e746'):
            runtime['mpss_metadata'] = dict(discarded='R58 interchanged SMP2P item directions',
                                            liveness='unverified', authentication='unverified')
        result.update(capture='correlated', runtime=runtime)
    if archive_snapshot(folder)!=before:
        raise ValueError('archive changed between verification and reporting')
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('boots', nargs='*', default=['pending','touch-staged'])
    args = parser.parse_args()
    print(json.dumps([audit(token) for token in args.boots], indent=2))
