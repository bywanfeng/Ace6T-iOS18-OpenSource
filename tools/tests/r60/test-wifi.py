#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the exact WLAN counters. --local also stages and compiles one 22G100 object."""
import argparse
import json
import os
from pathlib import Path
import runpy
import struct
import subprocess as sp
import tempfile

ROOT = Path(__file__).resolve().parents[3]
SCRIPTS = ROOT / 'port-full74/device/scripts'
WIFI = runpy.run_path(str(SCRIPTS/'plr_wifi.py'))


def verify_donor_abi():
    """Verify both 22G100 type-11 call sites using the original IO80211 image."""
    image=ROOT/'packages/d74ap/ipsw/22G100/SystemOS.raw.dmg'
    assert image.is_file() and not image.is_symlink()
    volume=runpy.run_path(str(SCRIPTS/'plr_apfs_ro.py'))['APFSVolume'](image)
    try:
        prefix='/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e'
        main=volume.read_file(volume.lookup(prefix)[0])
        off,n=struct.unpack_from('<II',main,0x1c0)
        images=[]
        for i in range(n):
            address,_,_,name,_=struct.unpack_from('<QQQII',main,off+i*32)
            if main[name:main.index(b'\0',name)].endswith(b'/IO80211'):
                images.append(address)
        assert images==[0x21037a000]
        inode=volume.lookup(prefix+'.38')[0]
        header=volume.read_file_range(inode,0,4096)
        assert header[88:104].hex()=='0669710c3b26308d863b4e833c491847'
        off,n=struct.unpack_from('<II',header,0x138)
        maps=[struct.unpack_from('<QQQ',header,off+i*56) for i in range(n)]
        def word(addr):
            base,size,pos=next(row for row in maps if row[0]<=addr<row[0]+row[1])
            assert addr+4<=base+size
            return struct.unpack('<I',volume.read_file_range(inode,pos+addr-base,4))[0]
        def branch(addr,target,link):
            assert word(addr)==(0x94000000 if link else 0x14000000)|(((target-addr)//4)&0x3ffffff)
        assert word(images[0])==0xfeedfacf
        for at,frame,call in [(0x210399d24,0xb0,0x210399d78),(0x210392d7c,0x90,0x210392dd4)]:
            # MOV W8, #value and STUR W8, [X29, #field - frame].
            for pos,field,value in [(at,16,11),(at+8,24,0x8d8)]:
                assert word(pos)==0x52800008|(value<<5)
                assert word(pos+4)==0xb80003a8|(((field-frame)&0x1ff)<<12)
            assert word(call-8)==0xd10003a1|(frame<<10)  # SUB X1, X29, #frame
            branch(call,0x210393138,True)
        branch(0x2103931c8,0x21038a874,False)
        # The IO80211 dispatcher loads GET 0xc02869c9 before the ioctl.
        assert word(0x21038af78)==0x52800001|(0x69c9<<5)
        assert word(0x21038af7c)==0x72a00001|(0xc028<<5)
    finally:
        volume.close()
    print('PASS original 22G100 IO80211, two type-11 request sites of 2264 bytes and GET dispatcher')


def host(temp, env):
    source = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
enum { Ssid=1,AuthType=2,CipherKey=3,Channel=4,PowerSave=5,Bssid=9,Scan=10,ScanResult=11,
       Capabilities=12,State=13,PhyMode=14,OpMode=15,Rssi=16,Noise=17,Power=19,Associate=20,
       AssociateResult=21,Disassociate=22,SupportedChannels=27,Locale=28,Deauth=29,
       DriverVersion=43,HardwareVersion=44,Country=51,ScanMultiple=86,ScanCacheClear=90,
       CurrentNetwork=103,HardwareChannels=254,kRssiEvent=39,kMillisecondScale=1 };
uint32_t wifiDaemonPid,registryOpens,requestCount,scansCompleted,resultsRead;
uint64_t tick;
uint64_t mach_absolute_time(){return tick;}
void clock_interval_to_deadline(unsigned n,int,uint64_t *out){*out=tick+n;}
char line[256], previous[256]; unsigned count;
template<class... T> void IOLog(const char* format,T... args){
    memcpy(previous,line,sizeof(previous));
    const int n=snprintf(line,sizeof(line),format,args...);
    assert(n>0 && n<256);
    ++count;
}
''' + WIFI['COUNTERS'] + r'''
int main(){
    plrWlanRecord(0,INT32_MIN,0);
    assert(!strcmp(line,"PLR wlan v1 kind=0 code=0 err=0 n=1\n"));
    plrWlanRecord(1,INT32_MAX,-1);
    assert(!strcmp(line,"PLR wlan v1 kind=1 code=0 err=255 n=1\n"));
    plrWlanRecord(2,39,0);
    assert(!strcmp(line,"PLR wlan v1 kind=2 code=39 err=0 n=1\n"));
    plrWlanRecord(3,2,60);
    assert(!strcmp(line,"PLR wlan v1 kind=3 code=2 err=60 n=1\n"));
    plrWlanRecord(4,10,1);
    plrWlanRecord(1,20,22);
    assert(!strcmp(line,"PLR wlan v1 kind=1 code=20 err=22 n=1\n"));
    for(int i=0;i<1000000;i++) plrWlanRecord(1,20,0);
    assert(count==25 && plrEventPosts==1 && plrFailures==3);
    plrWlanSnapshot(); plrWlanSnapshot();
    assert(!strcmp(previous,"PLR wlan v2 sample=1 daemon=0 opens=0 req=0 scans=0 reads=0 joins=0 events=1 errors=3\n"));
    assert(!strcmp(line,"PLR wlan v3 sample=1 short=0 prefix=0 stale=0 busy=0\n"));
    wifiDaemonPid=77; registryOpens=requestCount=scansCompleted=resultsRead=plrJoinRequests=plrEventPosts=plrFailures=UINT32_MAX;
    plrScanShort=plrScanPrefix=plrScanStale=plrScanBusy=UINT32_MAX;
    for(int i=0;i<100;i++){tick+=300000;plrWlanSnapshot();}
    assert(count==153 && strstr(previous,"sample=64 daemon=1 opens=4294967295")!=nullptr);
    assert(!strcmp(line,"PLR wlan v3 sample=64 short=4294967295 prefix=4294967295 stale=4294967295 busy=4294967295\n"));
}
'''
    exe = temp / 'test-wlan'
    sp.run(['clang++', '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror',
            '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
            '-x', 'c++', '-', '-o', exe], input=source, text=True, env=env, cwd=temp, check=True)
    sp.run([exe], env=env, cwd=temp, check=True)
    print('PASS WLAN enum bounds, error separation, sparse emission and capped worker snapshots')


def exercise_copyout(temp,env,stage,net):
    def section(first, after):
        start=net.index(first)
        return net[start:net.index(after,start)]

    # Build the staged functions verbatim. Only the lock, clock, notification
    # and copyout boundaries come from the host harness.
    sections = [
        section('struct Request {','static_assert(sizeof(Request)'),
        section('struct RadioChannel {','struct ChannelList {'),
        WIFI['SCAN_STATE'],
        section('RadioChannel channelFor(', 'int replyValue('),
        section('int readScanResult(', 'int setRequest('),
        section('void ace6t_wifi_net_scan_complete(', '/* BUILD123_WIFI_LOCKFREE_SNAPSHOT */')]
    assert all(net.count(block)==1 for block in sections)
    (temp/'scan-generated.inc').write_text('\n'.join(sections))
    harness=Path(__file__).with_name('test-wifi-copyout.cpp').resolve()
    exe=temp/'test-copyout'
    sp.run(['clang++','-std=c++17','-O2','-Wall','-Wextra','-Werror','-pthread',
            '-fsanitize=address,undefined','-fno-sanitize-recover=all',
            '-I',temp,'-I',ROOT/'work/ios18/nuwa/package','-I',stage,harness,'-o',exe],
           cwd=temp,env=env,check=True)
    sp.run([exe],cwd=temp,env=env,check=True,timeout=20)
    print('PASS staged scan reads, 22G100 lengths, EFAULT retry, cache generation and overlapping readers')


def local(temp, env):
    stage = temp / 'stage'
    sp.run(['python3', '-B', SCRIPTS/'plr_peripherals.py', '--stage-only', stage],
           check=True, env=env, cwd=temp, stdout=sp.DEVNULL)
    source = stage / 'Ace6tWifiNet.cpp'
    net = source.read_text()
    assert net.index('if (!request.data || !request.length)', net.index('int readScanResult(')) < net.index('plrScanSlots[index] = PlrScanSlot::Reserved;')
    assert net.count('plrScanResetLocked(')==7 and net.count('++cursor;')==1
    assert net.index('__atomic_fetch_add(&plrJoinRequests') < net.index('const int status = isSet ?')
    assert net.count('kev_post_msg(&event)') == 1 and net.count('plrWlanSnapshot();') == 1
    assert 'plrWlanRecord(3, current ? 2 : 3, status);' in net and 'plrWlanRecord(3, 1, 0);' in net
    assert 'ssidBytes=%u keyBytes=%u' in net and 'refreshed rssi=%d snr=%d' in net
    try:
        WIFI['adapt'](net)
    except ValueError:
        pass
    else:
        raise AssertionError('second application must fail')
    build = Path(json.loads((ROOT/'port-full74/resolved.json').read_bytes())['output'])/'tree/build/plr-touch'
    recipe = json.loads((build/'build.json').read_bytes())
    record = next(r for r in recipe['records'] if Path(r['source']).name == source.name)
    args = record['args'].copy()
    assert '--target=arm64e-apple-ios18.6.0' in args and args.count('-o') == 1
    assert not any(s.startswith(('-M', '@', '-load', '-plugin', '-save-temps')) for s in args)
    args[0] = sp.check_output(['xcrun', '--find', 'clang'], text=True).strip()
    args[args.index('-o')+1] = '-'
    args[args.index(record['source'])] = str(source)
    c = sp.run(args, cwd=Path(record['recipe']).parent, env=env, capture_output=True)
    if c.returncode:
        raise RuntimeError(c.stderr.decode(errors='replace'))
    assert struct.unpack_from('<4I', c.stdout) == (0xfeedfacf, 0x100000c, 0xc0000002, 1)
    for version, keys in ((1, 'kind code err n'), (2, 'sample daemon opens req scans reads joins events errors'),
                          (3,'sample short prefix stale busy')):
        marker = 'PLR wlan v%d ' % version + ' '.join(k+'=%u' for k in keys.split()) + '\n'
        assert marker.encode() in c.stdout
    assert b'ssidBytes=%' in c.stdout and b'refreshed rssi=%' in c.stdout
    print('PASS real arm64e WLAN object, source guard, legacy diagnostics and status-only counters')
    exercise_copyout(temp,env,stage,net)


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('requires Python assertions')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--local', action='store_true')
    parser.add_argument('--abi',action='store_true',help='also verify the local unchanged 22G100 IO80211 request lengths')
    opts = parser.parse_args()
    if opts.abi:
        verify_donor_abi()
    scratch = ROOT/'work/r60-scratch/session/wifi'
    scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=scratch) as name:
        env = dict(os.environ, TMPDIR=name, CLANG_MODULE_CACHE_PATH=name+'/cache',
                   PLR_MPSS_CLIENT='0', PLR_PROJECT_ROOT=str(ROOT))
        host(Path(name), env)
        if opts.local:
            local(Path(name), env)
