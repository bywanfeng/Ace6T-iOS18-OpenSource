#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""PLR110 22G100 host model. Use --control R62/plr-peripherals for A/B."""
from pathlib import Path
import argparse
import hashlib
import os
import runpy
import subprocess as sp
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
DEV = ROOT/'port-full74/device'
SCRIPT = DEV/'scripts/plr_wifi.py'
WIFI = runpy.run_path(str(SCRIPT))
SCAN = runpy.run_path(str(HERE.parent/'r61/test-wifi.py'))


def part(text, first, end):
    i = text.index(first)
    return text[i:text.index(end,i)]


def run(tmp, src, old=False, stage=None):
    exe = tmp/'fixture'
    flags = ['-std=c++17','-Wall','-Wextra','-Werror','-O1','-fsanitize=address,undefined',
             '-fno-sanitize-recover=all','-I',tmp]
    if stage:
        flags += ['-I',stage]
    if old:
        flags += ['-DR62']
    sp.run(['xcrun','clang++',*flags,src,'-o',exe],check=True,cwd=tmp)
    sp.run([exe],check=True,cwd=tmp,timeout=30)


def service(tmp):
    src=(DEV/'package/PlrWifiConfig.c').read_text()
    action=part(src,'static int plr_reapply(', '// A service registration,')
    assert not any(x in action for x in ('CommitChanges','SetValue','AddService','SetCurrent'))
    (tmp/'actual-apply.inc').write_text(action)
    exe=tmp/'sc'
    sp.run(['xcrun','clang','-std=c11','-O1','-Wall','-Wextra','-Werror','-I',tmp,
            '-fsanitize=address,undefined','-fno-sanitize-recover=all', HERE/'test-wifi-sc.c',
            '-framework','CoreFoundation','-o',exe],check=True,cwd=tmp)
    sp.run([exe],check=True,cwd=tmp,timeout=10)


def route(tmp):
    text = (DEV/'package/PlrWifiConfig.c').read_text()
    code = r'''
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cassert>
#include <sys/types.h>
#include <sys/socket.h>
#include <net/route.h>
#include <netinet/in.h>
''' + part(text,'struct PlrRoute {','static int station_routes(') + r'''
int main(){
    static_assert(sizeof(rt_msghdr)==sizeof(PlrRoute));
    uint8_t buf[sizeof(rt_msghdr)+16+16+4]{};
    rt_msghdr h{};
    h.rtm_version=RTM_VERSION; h.rtm_msglen=sizeof(buf);
    h.rtm_flags=RTF_UP|RTF_GATEWAY; h.rtm_index=4; h.rtm_addrs=7;
    auto *a=buf+sizeof(h);
    a[0]=a[16]=16; a[1]=a[17]=AF_INET; a[20]=1;
    auto ask=[&](){memcpy(buf,&h,sizeof h);return route_flags(buf,sizeof buf,4);};
    assert(ask()==1 && route_flags(buf,sizeof buf,1)==0);
    h.rtm_flags|=0x1000000; assert(ask()==2);
    h.rtm_flags|=RTF_REJECT; assert(!ask());
    h.rtm_flags=RTF_UP|RTF_GATEWAY; a[4]=10; assert(!ask());
    a[4]=0; a[20]=0; assert(!ask());
    a[20]=1; a[32]=16; assert(ask()==-1); a[32]=0;
    for(size_t i=1;i<sizeof buf;++i)assert(route_flags(buf,i,4)==-1);
    h.rtm_msglen=0; assert(ask()==-1);
    puts("PASS 22G100 v5 route framing, default/scoped/wrong interface/reject/truncation");
}
'''
    path = tmp/'route.cpp'
    path.write_text(code)
    run(tmp,path)


def check(stage,tmp,old):
    net=(stage/'Ace6tWifiNet.cpp').read_text()
    probe=(stage/'Ace6tWifiProbe.cpp').read_text()
    out=part(net, 'errno_t output(' if old else 'mbuf_tag_id_t plrWifiTag;', 'void detached(')
    dequeue=part(net,'unsigned ace6t_wifi_net_next_tx(', '/* BUILD122_WIFI_RX_BATCH */')
    limit=part(net, 'kTxQueueLimit = ', '; /* BUILD125')
    (tmp/'actual-data.inc').write_text('constexpr unsigned '+limit+';\n'+out+dequeue)
    ring=part(probe, '    bool dataTxAvailableWithTail(', '    unsigned drainTxReturns()')
    if not old:
        ring+=part(probe,'    struct PlrBatch {', '    unsigned readTclTail()')
        ring+='};\n'+part(net,'bool ace6t_wifi_net_commit_tx(', 'void ace6t_wifi_net_stop() {')
    else: ring+='};\n'
    (tmp/'actual-ring.inc').write_text(ring)
    run(tmp,HERE/'test-wifi-data.cpp',old)
    # Reuse the exact staged SET 10/86 and GET 11 extraction, including TLVs.
    SCAN['exercise'](stage,tmp,os.environ)
    prefix=(HERE.parent/'r61/test-wifi-scan.cpp').read_text().split('int main() {')[0]
    test=tmp/'survey.cpp'
    join=part(net,'bool ace6t_wifi_net_join_request(', 'bool ace6t_wifi_net_radio_enabled()')
    test.write_text(prefix+join+(HERE/'test-wifi-scan.cpp').read_text())
    run(tmp,test,old,stage)
    if old: return
    assert 'config.start = plrTxStart;' in net and 'config.pre_enqueue = output;' in net
    assert 'IFNET_INIT_LEGACY' not in net and 'if (resume) ifnet_start(interface);' in net
    assert 'plrTakeChannels(remaining, pumpData != nullptr)' in probe
    assert 'path.count(nativePacket' in probe and 'path.count(ether' in probe
    assert 'ace6t_wifi_net_traffic();' in probe
    contents=part(probe,'uint16_t le16(', 'void observeWlanDebug(')
    contents+=part(probe,'constexpr unsigned kEtherHeader =', ', kEapolKeyHeader')+';\n'
    contents+=part(probe,'uint16_t be16(', 'struct DhcpTrial')
    contents+=part(probe,'struct PlrPath {','using ScanDataPoll')
    (tmp/'actual-path.inc').write_text(contents)
    run(tmp,HERE/'test-wifi-path.cpp')


def main():
    assert __debug__
    cli=argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--control',type=Path)
    cli.add_argument('--source',action='store_true')
    a=cli.parse_args()
    with tempfile.TemporaryDirectory(prefix='plr-wifi63-') as directory:
        root=Path(directory)
        route(root)
        service(root)
        assert 'ifnet_enqueue(ifp, packet)' in WIFI['TXSTART']
        assert 'plrRecent(' in WIFI['SCAN_STATE'] and 'PlrPath' in WIFI['PATH_STATS']
        if a.source: return
        if a.control:
            for f,h in (
                ('Ace6tWifiNet.cpp','7dee1a59acbc04ad36743e1c36b2695dacda3211fbe82c1d366f36a5e2229b70'),
                ('Ace6tWifiNet.h','dc5206907ad7c0d378b6cdfb5d91d4567ace75dd9cc03223ca1c5301dda014d5'),
                ('Ace6tWifiProbe.cpp','9a10663dbcbc6ec8ef9ce0c6256277bb10200efcc160c81c8598fec7219f5bc5')):
                assert hashlib.sha256((a.control/f).read_bytes()).hexdigest()==h
            (root/'old').mkdir()
            check(a.control.resolve(),root/'old',True)
        stage=root/'stage'
        sp.run([sys.executable,'-B',DEV/'scripts/plr_peripherals.py','--stage-only',stage],
               env=dict(os.environ,PLR_PROJECT_ROOT=str(ROOT),PLR_MPSS_CLIENT='0'),
               cwd=root,stdout=sp.DEVNULL,check=True)
        check(stage,root,False)
        print('PASS R63 host fixtures. No physical Wi-Fi, ifclassq or IP reachability verdict.')


if __name__=='__main__':
    main()
