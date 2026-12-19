#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Replay scan and DHCP cases on the Wi-Fi sources from the actual kernel build. No I/O to a network."""
import json
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory

root = Path(__file__).resolve().parents[3]
stage = Path(json.loads((root/'port-full74/resolved.json').read_bytes())['output'])/'tree/build/plr-touch/plr-peripherals'
nuwa = root/'work/ios18/nuwa/package/tests'
probe = (stage/'Ace6tWifiProbe.cpp').read_text()


def excerpt(begin, stop):
    i = probe.index(begin)
    return probe[i:probe.index(stop, i)]


def run(directory, source, cxx):
    exe = directory/'test'
    compiler, language, standard = ('clang++', 'c++', 'c++17') if cxx else ('clang', 'c', 'c11')
    subprocess.run(['xcrun', compiler, '-x', language, '-std='+standard, '-Wall', '-Wextra',
                    '-Werror', '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
                    '-I', directory, '-I', stage, '-', '-o', exe], input=source, text=True, check=True)
    subprocess.run([exe], check=True)


with TemporaryDirectory() as tmp:
    directory = Path(tmp)
    (directory/'libkern').mkdir()
    (directory/'libkern/libkern.h').write_text('#include <string.h>\n')
    for name in ['wifi_scan_host.c', 'wifi_scan_result_host.c']:
        run(directory, (nuwa/name).read_text().replace('#include "../WifiScan', '#include "WifiScan'), False)
    limit = re.search(r'constexpr CeTxPipe kWmiTx\{[^}]+, (\d+)\};', probe)[1]
    source = r'''
#include <cassert>
#include <cstring>
#include <cstdio>
#include "Ace6tWifiNet.h"
#define IOLog(...) ((void)0)
uint32_t nativeDhcpSeen, nativeOffer, nativeAck;
''' + excerpt('uint16_t le16(', 'void observeWlanDebug(') + excerpt(
        'constexpr unsigned kEtherHeader =', ', kEapolKeyHeader') + ';\n' + excerpt('uint16_t be16(', 'struct DhcpTrial') + '''
struct Htc {
    unsigned creditBytes;
    struct { unsigned maxBytes; } kWmiTx{''' + limit + '''};
''' + excerpt('unsigned scanChannelCapacity()', 'void sendControl(') + r'''
};
int main() {
    static_assert(kAce6tWifiChannelCount == 26);
    for (unsigned i = 0; i < kAce6tWifiChannelCount; ++i)
        for (unsigned j = 0; j < i; ++j) assert(kAce6tWifiChannels[i] != kAce6tWifiChannels[j]);
    for (unsigned b = 0; b <= 4096; ++b) {
        unsigned n = Htc{b}.scanChannelCapacity();
        if (n) assert(32 + 28*n <= b && 32 + 28*n <= Htc{b}.kWmiTx.maxBytes);
        assert((n >= 12) == (b >= 368));
        assert((n >= 26) == (b >= 760));
    }
    uint8_t mac[6] = {2, 0, 0, 0, 0, 1};
    uint8_t frame[14+20+8+256]{};
    uint8_t *ip = frame+14, *udp = ip+20, *p = udp+8;
    putNetwork16(frame+12, 0x800);
    ip[0]=0x45; ip[9]=17; putNetwork16(ip+2, sizeof(frame)-14);
    putNetwork16(udp+4, 264);
    p[1]=1; p[2]=6; p[4]=42; p[16]=7;
    memcpy(p+28, mac, 6);
    uint8_t opts[]={99,130,83,99,53,1,0,54,4,8,0,0,0,50,4,7,0,0,0,255};
    memcpy(p+236, opts, sizeof(opts));
    DhcpTrace d;
    auto feed = [&](unsigned type, unsigned want, unsigned bytes = sizeof(frame)) {
        bool tx=type==1 || type==3;
        p[0]=tx ? 1 : 2; p[242]=type;
        putNetwork16(udp,tx ? 68 : 67); putNetwork16(udp+2,tx ? 67 : 68);
        d.observe(frame,bytes,mac,tx);
        assert(d.seen==want && nativeDhcpSeen==want);
    };
    for (unsigned b=0; b<sizeof(frame); ++b) feed(1,0,b);
    p[28]^=1; feed(1,0); p[28]^=1;
    ip[6]=0x20; feed(1,0); ip[6]=0;
    p[244]=255; feed(1,0); p[244]=4;
    feed(5,0); feed(1,1); feed(5,1);
    p[4]++; feed(2,1); p[4]--; feed(2,3);
    p[251]++; feed(3,3); p[251]--; feed(3,7);
    p[245]++; feed(5,7); p[245]--;
    p[16]++; feed(5,7); p[16]--; feed(5,15);
    assert(nativeOffer==7 && nativeAck==7);
    p[4]++; feed(1,1); assert(!nativeOffer && !nativeAck);
    puts("PASS 26 unique channels, 4097 credit sizes, DHCP DORA, truncation, mismatches and new transaction");
}
'''
    run(directory, source, True)
