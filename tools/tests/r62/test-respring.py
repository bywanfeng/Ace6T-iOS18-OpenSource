#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline regression for R61-12. Read only the pinned local capture and D74AP 22G100 cache.

Verify symbol names at function starts. A return PC may equal the start of
an unrelated function. No device, mount, log payload output or iOS execution.
"""
import argparse
import bisect
from contextlib import closing
import hashlib
import json
from pathlib import Path
import re
import runpy
import struct

if not __debug__:
    raise SystemExit('Run with assertions enabled')
ROOT = Path(__file__).resolve().parents[3]
BRIDGE = runpy.run_path(str(ROOT/'tools/check-plr-bridge.py'))
BOOT = '27dd9857c1e9f76d'
LOG = '8be48e939b838efbcb314de375ccea9487b86cc1f6d64dc93fd088bc723c1ac8'
IMAGE = '86d406220df822d6c2fe85c405e767333cc2dd4249608388f9b963a761e0c151'
ABI = 'libc++abi.dylib'
FRAMES = (
    ('libsystem_kernel.dylib', '___pthread_kill'),
    ('libsystem_c.dylib', '_abort'),
    (ABI, '_abort_message'),
    (ABI, '__ZL28demangling_terminate_handlerv'),
    ('libobjc.A.dylib', '__ZL15_objc_terminatev'),
    (ABI, '__ZSt11__terminatePFvvE'),
    (ABI, '__ZN10__cxxabiv1L12failed_throwEPNS_15__cxa_exceptionE'),
    (ABI, '___cxa_throw'),
)


def capture(folder):
    boot = json.loads((folder/'boot.json').read_bytes())
    meta = json.loads((folder/'xnu-usb.json').read_bytes())
    assert boot['nonce'] == meta['boot_id'] == BOOT and boot['image_sha256'] == IMAGE
    assert (boot['machine'], boot['donor'], boot['build']) == ('PLR110','D74AP','22G100')
    assert meta['state'] == 'disconnected' and meta['bytes'] == 952128873
    assert BRIDGE['sha'](folder/'boot.img') == IMAGE
    raw = folder/'xnu.log'
    assert raw.stat().st_size == meta['bytes'] and BRIDGE['sha'](raw) == meta['sha256'] == LOG
    # Raw offsets in the hashed capture. LF boundaries only, no splitlines() or live.log.
    with raw.open('rb') as f:
        f.seek(950964044)
        tail = f.read().split(b'\n')
    assert not tail[0] and tail[1].startswith(b'FXUI v2 us=1132832788 src=4 ')
    assert not any(line.startswith(b'FXUI ') for line in tail[2:])
    at = tail.index(b'PLR exit request 62 backboardd wait-status=6')
    assert 950964044 + sum(len(line)+1 for line in tail[:at]) == 951586802
    rows = tail[at:at+28]
    waits = [line for line in tail[:at] if line.startswith(b'PLR gpuwait v1 ')]
    assert b' us=1749397932 ' in waits[-1] and b' rc=0 ' in waits[-1]
    assert rows[6] == b'PLR exec 1296 backboardd'
    assert rows[20] == b'PLR SIGKILL target=418 context=26/runningboardd ns=15 code=0x0'
    assert rows[21] == b'PLR exit request 418 SpringBoard wait-status=9'
    assert rows[27] == b'PLR exec 1298 SpringBoard'
    hdr = re.fullmatch(rb'PLR backboardd pid=62 sig=6 base=[a-f0-9]+ cacheSlide=([a-f0-9]+)', rows[1])
    assert hdr and int(hdr[1],16) == 0x13854000
    assert re.fullmatch(rb'  PC( [0-9a-f]+){4}',rows[2]) and re.fullmatch(rb'   ( [0-9a-f]+){4}',rows[3])
    return [int(p,16)-int(hdr[1],16) for p in rows[2].split()[1:]+rows[3].split()]


def symbol_table(cache):
    """Match .symbols to the dyld cache UUID before looking up arm64e local nlists."""
    base = cache.parts[0][0]
    node = BRIDGE['inode'](cache.vol, BRIDGE['DYLD']+'.symbols')
    header = cache.read(node,0,104)
    assert header[88:104] == cache.memory(base+0x190,16)
    start,length = struct.unpack_from('<QQ',header,72)
    nt,nn,st,sn,et,en = struct.unpack('<6I',cache.read(node,start,24))
    assert en == len(cache.images) and max(nt+16*nn,st+sn,et+16*en) <= length
    entries = {base+off:(i,n) for off,i,n in struct.iter_unpack('<QII',cache.read(node,start+et,en*16))}
    assert set(entries) == set(cache.images.values())

    def lookup(name):
        va = cache.images[name]
        i,n = entries[va]
        assert i+n <= nn
        locals_ = {addr:pos for pos,t,_,_,addr in
                   struct.iter_unpack('<IBBHQ', cache.read(node,start+nt+i*16,n*16)) if (t&0xe)==0xe}
        commands = list(BRIDGE['commands'](cache.header(name)))
        link,offset = next(struct.unpack_from('<Q8xQ',cmd,24)
                           for k,cmd in commands if k==0x19 and cmd[8:18]==b'__LINKEDIT')
        pos,size = struct.unpack_from('<II',dict(commands)[0x26],8)  # LC_FUNCTION_STARTS
        starts = []
        delta = shift = 0
        for byte in cache.memory(link+pos-offset,size):
            delta |= (byte & 127)<<shift
            if byte & 128:
                shift += 7
                assert shift < 64
            elif not delta:
                break
            else:
                va += delta
                starts.append(va)
                shift = delta = 0
        return starts, locals_, cache.library(name)[1]

    images = {}
    for library,symbol in FRAMES:
        name, = [p for p in cache.images if p.endswith('/'+library)]
        if name not in images:
            images[name] = lookup(name)
        starts, private, exported = images[name]
        if symbol in exported:
            address = exported[symbol]
        else:
            address, = [a for a,p in private.items() if 0<p<sn and
                        cache.read(node,start+st+p,len(symbol)+1)==symbol.encode()+b'\0']
        index = bisect.bisect_left(starts,address)
        assert starts[index] == address
        yield address,starts[index+1]


def verify(cache, pcs):
    assert len(pcs) == len(FRAMES)
    functions = list(symbol_table(cache))
    for i,pc in enumerate(pcs):
        start,stop = functions[i]
        call = pc-4 if i else pc
        assert start<=call<stop
        print(i, hex(pc), hex(call), FRAMES[i][1], '+'+hex(call-start))
    assert [i for i,pc in enumerate(pcs) if pc == functions[i][1]] == [2,6,7]

    def branch(at):
        w, = struct.unpack('<I',cache.memory(at,4))
        assert w>>26 == 0x25
        return at+4*BRIDGE['signed'](w&0x3ffffff,26)

    assert branch(pcs[7]-4)==functions[6][0] and branch(pcs[6]-4)==functions[5][0]
    assert branch(pcs[3]-4)==functions[2][0]
    # The throw function calls through an ADRP / ADD / BR x16 island.
    stub = branch(pcs[7]-12)
    adrp,add,br = struct.unpack('<III',cache.memory(stub,12))
    assert adrp&0x9f00001f==0x90000010 and add&0xffc003ff==0x91000210 and br==0xd61f0200
    pages = BRIDGE['signed'](((adrp>>5)&0x7ffff)*4+((adrp>>29)&3),21)
    target = (stub&~4095)+4096*pages+((add>>10)&4095)
    assert target==cache.library('/usr/lib/system/libunwind.dylib')[1]['__Unwind_RaiseException']
    print('PASS pinned R61-12 SIGABRT and relaunch, 8 frames checked, exception caller unavailable')


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    # Isolated trees have local generated files and a separate archive root.
    root = ROOT.parents[2] if ROOT.parts[-3:]==('work','r62-scratch','isolated') else ROOT
    parser.add_argument('--capture', type=Path, default=root/'work/full74/out'/BOOT)
    args = parser.parse_args()
    trace = capture(args.capture)
    with closing(BRIDGE['APFSVolume'](str(BRIDGE['IMAGES']/'SystemOS.raw.dmg'))) as vol:
        verify(BRIDGE['Cache'](vol),trace)
