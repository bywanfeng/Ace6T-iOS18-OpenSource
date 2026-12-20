#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline protocol and event delivery. No sockets, serial hardware or personal data."""
from pathlib import Path
import hashlib,json,os,runpy,subprocess as sp,sys,tempfile,zlib
from unittest.mock import patch
root=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(root/'work/full74'))
import plrui,xnuusb
if not __debug__:raise SystemExit('assertions required')
h=plrui.Health()
w=h.device.wifi
up=b'Ace6t Wi-Fi: link up generation=4 frequency=5180 rssi=-41 snr=7'
address=b'Ace6t Wi-Fi: BSD IPv4 ready generation=4 dhcpTrace=f'
route=b'PLR wlanroute v1 ms=323 setup=1 primary=1 router=1 dns=1 route='
path=b'PLR wlanpath v1 gen=4 n=1 dora=15 addr=1 router=1 mask=1 dns=1 arp=1/2 matched=3/4 dns53=1/0 replies=0'
ip=b'PLR wlanip v1 gen=4 n=2 ip4=9/7 ip6=5/6 offnet=8/7 tcp=4/5 udp443=2/1 reject=0/6 mask=ff'
for s in [b'FXLOG 1760000000.000 ace6t-wifi-dhcp[4] station=en0 config=0 link=0 ipv4=0 lease=-1',
          b'PLR exit request 4 ace6t-wifi-dhcp wait-status=9',address,
          b'FXLOG 1760000000.000 helper[14] '+up, path]:
    h.feed(s)
assert 'station' not in w and 'association' not in w and 'path' not in w and w['helper_exits']==1
for s in [b'Ace6t Wi-Fi: radio power=1 generation=3',
          b'Ace6t Wi-Fi: association request len=176 generation=4 ssidBytes=4 keyBytes=1 cipher=3 status=0',
          up,b'Ace6t Wi-Fi DHCP phase=f',address,path,ip,
          b'PLR wlancache v1 served=2 mask=af',
          b'PLR wlanq v1 depth=64 accepted=81 hold=1 resume=1 stale=3 advisory_or_error=2 rxerr=0',
          b'PLR wlansurvey v1 linked=1 mask=ff directed=0 bursts=3 elapsed_ms=920 status=-5']:
    h.feed(s)
assert w['association']==dict(gen=4,linked=True,bsd_ipv4=True,dhcp_trace=15)
assert w['path']['matched']==[3,4] and w['ip']['reject']==[0,6] and w['ip']['mask']==255
assert w['cache']['mask']==175 and w['q']['depth']==64 and w['survey']['status']==-5
assert 'internet' not in w
for r in range(-1,4):
    h.feed(route+str(r).encode())
    assert w['route']['route']==r
for x in [b'4',b'-2',b'1 extra=0',b'1\0']:h.feed(route+x)
assert w['route']['route']==3
h.feed(route+b'2 apply=16')
assert w['last_apply']==dict(ms=323,rc=16)
h.feed(route+b'3 apply=-1')
assert w['route']['route']==3 and w['last_apply']['rc']==16
h.feed(route+b'0 apply=-2')
assert w['route']['route']==3
h.feed(route+b'1 apply=0')
assert w['last_apply']['rc']==0
h.feed(b'Ace6t Wi-Fi: radio power=0 generation=5')
h.feed(b'Ace6t Wi-Fi: radio power=1 generation=6')
for s in [up,address,path,ip]:h.feed(s)
assert not set(('association','path','ip','route'))&w.keys()
for s in [b'PLR areserve v1 present=1 raw=2 final=2 flags=1 bound=1 disjoint=1 outside=1 assign=0 dma=0',
          b'PLR aprotect v1 muted=1 profile=1 vi_live=0 play=0',
          b'PLR audio v1 phase=2 apm=0 rpc=5 heap=7 pool4m=0 wait_ms=0 polls=1 rc=45 assign=0 audio_dma=0 play=0',
          b'PLR aintent v1 state=2 asked=1 ack=1 commands=21 staged=1 rpc_data=0 graph_sent=0 play=0']:
    h.feed(s)
a=h.report()['device_observations']['audio']
assert a['areserve']['outside'] and not a['aintent']['play'] and a['aprotect']['muted'] and not a['play']
print('PASS generation boundaries, scoped routes 0..3, helper reaping, audio records across worker phases')
with tempfile.TemporaryDirectory() as folder:
    base=Path(folder)
    capture=runpy.run_path(str(root/'tools/tests/r62/test-capture.py'))
    (base/'generated.m').write_text(capture['device']['make_logdump_source'](True))
    src=r"""
#define main plrHostFixtureMain
#include "generated.m"
#undef main
#include <assert.h>
int main(void) {
    assert(plrUiStart());
    uint64_t start=11;
    assert(!plrUiIdle(start,start+89999999));
    assert(plrUiIdle(start,start+90000000));
    plrUiLast=21;
    assert(!plrUiIdle(start,start+90000000));
    plrUiInFlight=1;
    assert(!plrUiIdle(start,21+90000000));
    plrUiInFlight=0;
    assert(!plrUiReopen(plrUiNow()));
    dispatch_sync(plrUiQueue,^{
        for(unsigned i=1;i<=12;i++) {
            const char *s="test repeated log\nPLR exit request 8 SpringBoard wait-status=5";
            plrUiEmit(3,8,i,0x400,16,100+i,23,50000+i,"Preferences",s,strlen(s));
        }
    });
    // Fake the clock only for the idle threshold, never a device receipt.
    uint64_t now=plrUiNow();
    if (now>90000100) assert(plrUiReopen(1));
    return 0;
}"""
    buf=capture['run_c'](base,'idle',src,True)
    assert buf.count(b'FXUI v3 ')==10
    raw=b'PLR XNU USB CDC ACM v1\n'+buf+b'PLR osloss v1 us=60000 stream=2 persistent=1 msgbuf=4 streamed=890\n'*2
    raw+=b'QCOM USB LOSS overflow=3 contention=4 transport=1\n'*2
    api=runpy.run_path(str(root/'tools/tests/r60/test-ui-stream.py'))
    dest=base/api['TEST']
    stats=api['prepare'](dest)
    actual=os.read
    it=iter(raw[i:i+7] for i in range(0,len(raw),7))
    with patch.object(os,'read',side_effect=lambda fd,n:next(it,b'') if fd==-22 else actual(fd,n)), \
         patch.object(xnuusb.select,'select',return_value=([-22],[],[])):
        assert xnuusb.receive(-22,dest,stats,lambda state:None,15)=='disconnected'
    d=stats['ui_health']
    assert d['decoder']['messages']==12 and d['decoder']['references']==10
    assert d['usb_lost_bytes_last_cumulative']==dict(overflow=3,contention=4,transport=1)
    assert d['os_dropped_messages']['stream']==2 and d['os_loss_records']==0
    assert d['last_fxui_rx_ns'] and d['last_fxui_rx'] and 'system_stream_loss' in d['warnings']
    assert not d['device_observations']['exit_signals']
    assert not stats['redacted_lines'] and stats['sha256']==hashlib.sha256(raw).hexdigest()
    assert (dest/'live.log').read_bytes().count(b'test repeated log')==12
    def show(option):
        return sp.check_output([sys.executable,'-B',root/'tools/watch-ios-log.py','--once','--out',base,
                                '--boot',api['TEST'],'--color','never',option])
    assert show('--raw')==raw and show('--full').count(b'test repeated log')==12
    small=show('--compact')
    assert small.count(b'test repeated log')==1 and b'repeats +11' in small
    assert b'test repeated log' not in show('--kernel')
    print("PASS idle criteria, real FXUI v2/v3 to CDC in 7 B chunks, 12 exact events, one compact row + 11 repeats, OS/USB counters and RX clock")
