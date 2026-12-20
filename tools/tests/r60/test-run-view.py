#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline mixed-wire replay. --archives also checks R56+ and R59 aggregate observations."""
import argparse
import io
import json
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile
import tracemalloc

TOOLS = Path(__file__).resolve().parents[2]
WATCH = TOOLS/'watch-ios-log.py'
REPORT = runpy.run_path(str(TOOLS/'check-plr-run.py'))
VIEW = REPORT['VIEW']
SUMMARY = REPORT['summarize']
OPEN = b'FXLOG local stream open all=1 labels=42 flags=120 log=1 trace=1 objc=1 monitor=1'
FAKE_EXIT = b'PLR exit request 9 SpringBoard wait-status=5'
TRUE_BUS = b'PLR exit request 17 backboardd wait-status=a'
FAKE_MPSS = b'PLR MPSS v1 sample=0 result=0 items=2 state=2 restart=0'
FAKE_RADIO = b'PLR radio v2 sample=1 auth=1 ready=1 port_errno=0'
COPY = b'PLR copy F1 test prep_us=2 copy_us=3 total_us=5 a829=1'
LEGACY = b'FXLOG   1.250 wifid[42] '


def frames(body,src=2,n=1,formatted=True):
    """Match PlrUiTrace framing, including escaped control bytes and trailing spaces."""
    parts=[]
    i=0
    while True:
        head=f'FXUI v2 us=100 src={src} pid=42 n={n} type=400 mt=ab tid=1f lv=2 i={len(parts)} end='.encode()
        cap=254-len(head)-len(b'1 z=00 ')
        chunk=bytearray()
        while i<len(body):
            c=body[i]
            piece=bytes([c]) if 32<=c<=126 and c not in (40,92) else f'\\x{c:02x}'.encode()
            if len(chunk)+len(piece)>cap:
                break
            chunk.extend(piece)
            i+=1
        end=(1 if formatted else 2) if i==len(body) else 0
        parts.append(head+f'{end} z={len(chunk):02x} '.encode()+chunk)
        assert VIEW['plrui'].wire.ui_frame(parts[-1])
        if end:
            return parts


def old(body):
    return b'FXUI v1 us=100 src=4 pid=7 n=1 k=3 i=0 end=1 cut=0 '+body


def packet(lines):
    return b'\r\n'.join(lines)+b'\r\n'


def viewer():
    with tempfile.TemporaryDirectory(prefix='run-view-') as temp:
        folder=Path(temp)
        boot='a'*16
        (folder/boot).mkdir()
        (folder/'pending').write_text(boot)
        path=folder/boot/'xnu.log'
        def view(*args):
            return subprocess.check_output([sys.executable,'-B',WATCH,'--out',folder,
                                            '--color','never','--once',*args])
        first=frames(b'x'*4097)[0]
        capacity=int(first.split(b' z=')[1][:2],16)
        prefix=b'x'*(capacity-4)
        payload=prefix+b'cross-frame '+b'P'*5000+'检查'.encode()+b' (\\)\x00\x1b\n'+FAKE_EXIT+b'  '
        pieces=frames(payload)
        data=packet([OPEN,pieces[0],TRUE_BUS,*pieces[1:],old(b'legacy user'),
                     LEGACY+b'legacy process',*frames(b'Unlisted\0unknown process',43),
                     *frames(b'',2,2,False),*frames(b'',2,3),b'PLR uievent v1 us=2 event=1 error=0'])
        path.write_bytes(data)
        assert view('--raw')==data
        assert view('--raw','-n','0')==b''
        assert view('--raw','-n','1')==data.splitlines(keepends=True)[-1]
        assert view('--kernel')==TRUE_BUS+b'\n'
        user=view('--user')
        assert len(user.splitlines())==8
        assert b'\x00' not in user and b'\x1b' not in user
        assert b'\\x00\\x1b\\n'+FAKE_EXIT+b'  \n' in user
        assert b'mt=171 tid=31 type=400 lv=2' in user
        assert user.count(b'[formatter unavailable]')==1
        assert b'P'*5000+'检查'.encode() in user
        assert view('--proc','SPRINGBOARD','--grep','cross-FRAME').count(b'cross-frame')==1
        assert len(view('--proc','unlisted,preferences','--proc','wifid').splitlines())==3
        assert not view('--kernel','--grep','SpringBoard')
        assert view().count(b'unknown process')==1
        path.write_bytes(packet([pieces[0],OPEN,pieces[1],b'FXUI bad',pieces[0]])+b'FXUI v2 partial')
        damaged=view('--user')
        for label in (b'incomplete stream restart',b'orphan FXUI',b'malformed FXUI',b'physical fragment'):
            assert label in damaged,label
        assert not view('--kernel')
        path.write_bytes(b'\r\nraw\x00\xff\rbinary\nno newline')
        assert view('--raw')==path.read_bytes()
        # An unfinished message cannot span boots, even with identical metadata.
        decoder=VIEW['Decoder']()
        records=list(decoder.events(VIEW['physical']([packet([pieces[0]]),None,packet(pieces[1:])])))
        assert records and all(event.kind=='fragment' for event in records)
        decoder=VIEW['Decoder']()
        decoder.limit=256
        assert not any(event.kind=='fxui' for event in decoder.events(VIEW['physical']([packet(pieces)])))
        assert decoder.issues['oversize']==1
    print('PASS complete and raw CLI replay, CRLF, multiline, filters, unknown label, gaps, restart and rotation')


def separation():
    injected=[FAKE_EXIT,TRUE_BUS,FAKE_MPSS,FAKE_RADIO,COPY,OPEN,
              b'ACE6T_GPU submit #7 proc=backboardd',b'PLR A829 frame=1 completed',
              b'PLR backboardd BUS n=1 pid=17 pc=1234 cacheSlide=20',
              b'PLR battery n=5',b'Wi-Fi DHCP phase=f',b'PLR addon unpack failed=0 err=0',
              b'NEVER_ECHO_THIS',b'FXLOG stream open']
    lines=[OPEN, b'FXLOG local stream opened', b'FXLOG local stream open extra']
    for i,fake in enumerate(injected):
        lines.extend([LEGACY+fake,old(fake),*frames(fake,n=i+1),b'kernel-prefix FXUI '+fake])
    header=b'PLR backboardd pid=17 sig=10 base=ff cacheSlide=20'
    lines.extend([header,*frames(b'separator'),b'  PC 1234',TRUE_BUS,
                  b'PLR exit request 18 backboardd wait-status=8a',b'PLR exit request 9 SpringBoard wait-status=6',
                  b'PLR exit request 1 SpringBoard wait-status=5 malformed',b'PLR copy F2 test prep_us=4 copy_us=6 total_us=10 a829=1',
                  b'PLR exit request 1 Preferences wait-status=5',b'FXLOG  2.00 ace6t-wifi-dhcp[42] station=en0 config=0 link=1 ipv4=1 lease=1'])
    live=packet([b'23:59:58.000 XNU '+LEGACY+TRUE_BUS,
                 b'23:59:59.800 XNU '+TRUE_BUS,
                 b'00:00:00.300 XNU PLR exit request 18 backboardd wait-status=8a'])
    out=SUMMARY(io.BytesIO(packet(lines)),io.BytesIO(live))
    assert out['backboardd_intervals_s']['median']==0.5
    assert out['fatal_signals']=={'SpringBoard sig=6':1,'backboardd sig=10':2,'Preferences sig=5':1}
    assert not out['backboardd_pc_samples'] and not out['radio']['observations'] and not out['mpss_metadata']['samples']
    assert out['frame_numbers']==[2]
    assert {k:v for k,v in out['observations'].items() if v}=={
        'logdump_stream':1,'ui_abort':1,'ui_sigbus':2,'wifi_dhcp_lease':1}
    assert out['wire_issues']['mixed']==len(injected)
    assert out['fxui_messages_for_target_processes']['Preferences']==len(injected)
    for marker in (b'FXLOG stream open',b'FXLOG local stream open sources=42',OPEN):
        assert SUMMARY(packet([marker]),b'')['observations']['logdump_stream']==1
    assert b'NEVER_ECHO_THIS' not in json.dumps(out).encode()
    assert SUMMARY(packet([FAKE_EXIT]),b'')['observations']['ui_trap']==1
    assert SUMMARY(packet([header,b'  PC 1234']),b'')['backboardd_pc_samples']=={'0x1214':1}
    print('PASS kernel evidence insulated from quoted FXUI v1/v2, legacy FXLOG and mixed records')


def bounded():
    class SparseTail:
        size=32*1024**3
        def seek(self,offset):
            self.position=offset
        def read(self,n):
            assert self.position+n==self.size and 0<n<=65536
            return b'x'*(n-6)+b'\ntail\n'
    stream=SparseTail()
    assert VIEW['tail_start'](stream,stream.size,1)==stream.size-5
    class LongLine:
        blocks=128
        def read(self,n):
            assert 0<n<=65536
            self.blocks-=1
            if self.blocks>=0:
                return b'x'*n
            return FAKE_EXIT+b'\n'+TRUE_BUS+b'\n' if self.blocks==-1 else b''
    tracemalloc.start()
    observed=SUMMARY(LongLine(),io.BytesIO())
    _,peak=tracemalloc.get_traced_memory()
    tracemalloc.stop()
    assert peak<3*1024**2 and observed['fatal_signals']=={'backboardd sig=10':1}
    assert observed['wire_issues']['physical_fragments']>1
    print('PASS virtual 32 GiB reverse tail and 8 MiB unterminated row, max traced bytes',peak)


def large():
    """Stream the full byte count through the analyzer without a disk image."""
    class Repeated:
        size=32*1024**3
        chunk=b'q'*65536
        offset=0
        def read(self,n):
            assert n==len(self.chunk)
            self.offset+=n
            if self.offset<self.size:
                return self.chunk
            if self.offset==self.size:
                end=FAKE_EXIT+b'\n'+TRUE_BUS+b'\n'
                return self.chunk[:-len(end)]+end
            return b''
    stream=Repeated()
    tracemalloc.start()
    report=SUMMARY(stream,io.BytesIO())
    _,peak=tracemalloc.get_traced_memory()
    tracemalloc.stop()
    assert stream.offset==stream.size+len(stream.chunk)
    assert report['fatal_signals']=={'backboardd sig=10':1}
    assert peak<3*1024**2
    print('PASS 32 GiB synthetic full sequential replay, max traced bytes',peak)


def archives():
    for name,signals,frames_count in [
            ('f32ca18d2e079845',{'SpringBoard sig=6':1,'backboardd sig=10':12},4),
            ('9cd56ad020ba9e18',{'SpringBoard sig=6':1,'cameracaptured sig=11':19},56)]:
        folder=VIEW['OUT']/name
        with (folder/'xnu.log').open('rb') as xnu,(folder/'live.log').open('rb') as live:
            report=SUMMARY(xnu,live)
        assert report['fatal_signals']==signals and len(report['frame_numbers'])==frames_count
        if frames_count==4:
            assert report['backboardd_intervals_s']==dict(n=11,minimum=26.905,median=53.807,maximum=133.799)
            assert len(report['backboardd_pc_samples'])==1
        else:
            assert report['observations']['logdump_stream']==1
            assert report['observations']['logdump_throttle_reports']==60
            assert sum(report['fxlog_lines_for_target_processes'].values())==7600
    print('PASS R56+ and R59 historical observations without duplicate live counts')


if __name__=='__main__':
    if not __debug__:
        raise SystemExit('Tests require Python assertions')
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archives',action='store_true')
    parser.add_argument('--large',action='store_true',help='push 32 GiB of synthetic input through the parser')
    args=parser.parse_args()
    viewer()
    separation()
    bounded()
    if args.archives:
        archives()
    if args.large:
        large()
