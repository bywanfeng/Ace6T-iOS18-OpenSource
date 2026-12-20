#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""R62 terminal only. Read a pinned raw stream and its host receipt index, emit aggregates."""
import argparse
from collections import Counter
from datetime import datetime, timedelta
import hashlib
import json
import mmap
from pathlib import Path
import re

BOOT = 'f4aff8b5186474d0'
BASE = (Path.home()/'Library/Application Support/Ace6T-iOS18/DeviceLogs/R62' /
        BOOT/'terminal-20261220-112105-963771060')
PINS = {
    'boot.json': '420f8e3081c041a55247ac5a6c14e1b8173b95fdaa9214bae14b58c7fc09a16d',
    'xnu.log': '4b62b7ca9c587a4474e63a7ba2b2a4b81267e1628e8e004f9ce382640f556ae6',
    'xnu-usb.json': '37d381d6b19e2f9d2e88cb5d0faee6b5631473da273e827abc836a85124ec5d4',
    'xnu-rx.jsonl': '22e577338b6fc9d895ad126fc00249183479acd8f52393918f14a7c2a24ac290',
}
IMAGE = '412623a6f89556627c36a141e290ff3117afc5164e6d133ba6fd7cacabb4f010'
ENFORCED = b'AMFI: Launch Constraint Violation (enforcing)'
ROLE = (b'WebContent', b'Networking', b'GPU')
RECORD = re.compile(
    re.escape(ENFORCED) +
    rb', error info: c\[\d+\]p\[\d+\]m\[\d+\]e\[\d+\], \(Constraint not matched\) '
    rb'launching proc\[vc: \d+ pid: ([1-9]\d*)\]: '
    rb'/System/Library/ExtensionKit/Extensions/(WebContent|Networking|GPU)Extension\.appex/'
    rb'com\.apple\.WebKit\.\2, launch type \d+, failure pro?')
FX_LAST = re.compile(
    rb'FXUI v2 us=(\d+) src=\d+ pid=\d+ n=\d+ type=[\da-f]+ mt=[\da-f]+ tid=[\da-f]+ '
    rb'lv=\d+ i=0 end=1 z=([\da-f]+) (.*)')
LOSS = re.compile(rb'QCOM USB LOSS overflow=(\d+) contention=(\d+) transport=(\d+)')
LINK = re.compile(rb'Ace6t Wi-Fi station linked generation=(\d+) frequency=\d+')
DORA = re.compile(rb'Ace6t Wi-Fi DHCP phase=([137f])')
IP = re.compile(rb'Ace6t Wi-Fi: BSD IPv4 ready generation=(\d+) dhcpTrace=f')
# Secondary negative check only. A token is never treated as proof of traffic.
TOKENS = (b'tcp', b'udp', b'dns', b'tls', b'http', b'arp', b'quic', b'router')


def check(ok, issue):
    if not ok:
        raise SystemExit('R62 check failed: ' + issue)


def records(line):
    """Require a kernel row starting in column zero; join only adjacent 255-byte prefixes."""
    i = 0
    while (m := RECORD.match(line, i)):
        yield i, int(m[1]), m[2]
        # In this capture truncated WebContent/Networking messages end exactly
        # at byte 255 of their console write. Never search an arbitrary suffix.
        if m.end() != i + 255:
            break
        i = m.end()


def boundaries(first):
    # Replay the first verified kernel record in unrelated message contexts.
    check(RECORD.match(first).end() == 255, 'fixture extent')
    a = first[:255]
    check(len(list(records(a * 4))) == 4, 'adjacent kernel prefixes')
    for prefix in (b'FXUI v2 ', b'FXLOG ', b'PLR exec ', b' '):
        check(not list(records(prefix + a)), 'quoted marker')
    for gap in (b'FXUI v2 ', b'FXLOG ', b' ', b'\n', b'\0'):
        check(len(list(records(a + gap + a))) == 1, 'interrupted prefix')
    check(not list(records(a[:-2])), 'short kernel prefix')
    check(not list(records(a.replace(b'.WebKit.WebContent', b'.WebKit.GPU'))), 'mismatched extension')


def meta(base, name):
    data = (base/name).read_bytes()
    check(hashlib.sha256(data).hexdigest() == PINS[name], name)
    return json.loads(data)


def receipts(base, usb, offsets):
    # Assign the packet containing the first byte of EACH prefix. A host
    # packet can cover several prefixes; equal stamps give wire order only.
    todo = sorted(offsets, reverse=True)
    stamps, digest = {}, hashlib.sha256()
    cursor = last = chunks = 0
    with (base/'xnu-rx.jsonl').open('rb') as f:
        for row in f:
            digest.update(row)
            msg = json.loads(row)
            clock = msg['monotonic_ns']
            check(msg['offset'] == cursor and msg['size'] > 0 and clock >= last, 'receipt continuity')
            cursor += msg['size']
            chunks += 1
            last = clock
            while todo and todo[-1] < cursor:
                stamps[todo.pop()] = (clock, msg['received'])
    check(digest.hexdigest() == PINS['xnu-rx.jsonl'], 'receipt SHA-256')
    check(not todo and cursor == usb['bytes'], 'receipt bounds')
    check(stamps[0][1] == usb['first_byte'] and stamps[cursor-1][1] == usb['last_byte'], 'receipt endpoints')
    return stamps, chunks


def run(base):
    boot, usb = meta(base, 'boot.json'), meta(base, 'xnu-usb.json')
    check(boot['nonce'] == usb['boot_id'] == BOOT and boot['image_sha256'] == IMAGE, 'boot identity')
    check((boot['machine'], boot['donor'], boot['build']) == ('PLR110', 'D74AP', '22G100'), 'target')
    with (base/'xnu.log').open('rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as raw:
        check(len(raw) == usb['bytes'] and hashlib.sha256(raw).hexdigest() == PINS['xnu.log'] ==
              usb['sha256'], 'raw SHA-256')
        def last(prefix, pattern):
            at = raw.rfind(prefix)
            check(at > 0 and raw[at-1] == 10, 'last marker line boundary')
            stop = raw.find(b'\n', at)
            m = pattern.fullmatch(raw[at:stop].rstrip(b'\r')) if stop != -1 else None
            check(m is not None, 'last marker frame')
            return at, m

        fx, frame = last(b'FXUI v2 ', FX_LAST)
        check(len(frame[3]) == int(frame[2], 16), 'last single-fragment FXUI length')
        _, loss = last(b'QCOM USB LOSS ', LOSS)
        check(raw.find(b' type=700 ') < 0 and raw.find(b' type=0700 ') < 0, 'OS loss notifications changed')
        link, assoc = last(b'Ace6t Wi-Fi station linked', LINK)
        ip, ready = last(b'Ace6t Wi-Fi: BSD IPv4 ready', IP)
        check(fx < link < ip and assoc[1] == ready[1], 'link order')
        check(raw.find(b'Ace6t Wi-Fi: BSD IPv4 ready') == ip, 'first address')
        dhcp, events = [], []
        line_counts = Counter()
        users = app = metrics = 0
        tokens = Counter()
        offset = link
        while offset < len(raw):
            stop = raw.find(b'\n', offset)
            if stop == -1:
                # Ignore an unterminated tail; the raw receipt is still verified.
                break
            line = raw[offset:stop].rstrip(b'\r')
            if (m := DORA.fullmatch(line)):
                dhcp.append((offset, m[1]))
            if offset > ip:
                if line.startswith((b'FXUI ', b'FXLOG ')):
                    users += 1
                else:
                    if line.startswith(b'IOUC RootDomainUserClient ') and b'MobileSafari' in line:
                        app += 1
                    metrics += int(line.startswith((b'PLR wlanip ', b'PLR wlanpath ', b'PLR wlanflow ')))
                    lower = line.lower()
                    for key in TOKENS:
                        tokens[key] += lower.count(key)
                    found = list(records(line))
                    if found:
                        if not events:
                            boundaries(line)
                        line_counts[len(found)] += 1
                        events.extend((offset+i, pid, role) for i, pid, role in found)
            offset = stop + 1
        check([x[1] for x in dhcp] == [b'1', b'3', b'7', b'f'] and dhcp[-1][0] < ip, 'DORA order')
        check(events, 'missing launch records')
        check(raw.find(ENFORCED) == events[0][0] and raw[ip:].count(ENFORCED) == len(events),
              'unclassified enforcing markers')
        tail = len(raw)-1
        partial_bytes = len(raw)-offset

    stamps, count = receipts(base, usb, {0, fx, link, ip, tail, *(o for o, _ in dhcp),
                                        *(o for o, _, _ in events)})
    def delta(a, b):
        return round((stamps[b][0]-stamps[a][0])/1e9, 6)
    def wall(at):
        dt = datetime.fromisoformat(stamps[at][1])
        check(dt.utcoffset() == timedelta(hours=9), 'JST')
        return int(dt.strftime('%H%M%S%f')[:9])
    def group(rows):
        return dict(records=len(rows), distinct_pids=len({pid for _,pid,_ in rows}),
                    first_jst_hhmmssmmm=wall(rows[0][0]), last_jst_hhmmssmmm=wall(rows[-1][0]),
                    first_after_ipv4_s=delta(ip, rows[0][0]), last_after_ipv4_s=delta(ip, rows[-1][0]))

    return dict(
        stream=dict(bytes=usb['bytes'], chunks=count, partial_tail_bytes=partial_bytes,
                    first_jst_hhmmssmmm=wall(0), last_jst_hhmmssmmm=wall(tail),
                    usb_overflow_bytes=int(loss[1]), usb_contention_bytes=int(loss[2]),
                    usb_transport_bytes=int(loss[3]), os_loss_notifications=0, os_losses_known=0,
                    last_fxui_jst_hhmmssmmm=wall(fx), last_fxui_device_us=int(frame[1]),
                    last_fxui_to_end_s=delta(fx, tail), last_fxui_to_ipv4_s=delta(fx, ip)),
        path=dict(link_jst_hhmmssmmm=wall(link), dora_jst_hhmmssmmm=[wall(o) for o,_ in dhcp],
                  ipv4_jst_hhmmssmmm=wall(ip), link_to_ipv4_s=delta(link, ip),
                  ipv4_to_end_s=delta(ip, tail), userspace_rows_after_ipv4=users,
                  safari_iouc_rows_after_ipv4=app, path_metrics_after_ipv4=metrics,
                  token_counts_after_ipv4={k.decode():v for k,v in tokens.items()}),
        launch=dict(**group(events), physical_lines=sum(line_counts.values()),
                    joined_lines=sum(n for k,n in line_counts.items() if k > 1),
                    additional_prefixes=len(events)-sum(line_counts.values()),
                    distinct_host_stamps=len({stamps[o][0] for o,_,_ in events}),
                    by_role={role.decode():group([e for e in events if e[2]==role]) for role in ROLE}))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('terminal', nargs='?', type=Path, default=BASE)
    result = run(parser.parse_args().terminal)
    print(json.dumps(result, indent=2))
