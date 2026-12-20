#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""PLR110 pinned C11 code checks + offline damage parser. No hardware or live paths."""
from pathlib import Path
from hashlib import sha256
import os, sys, tempfile, runpy, subprocess
if not __debug__:
    sys.exit('assertions required')
here=Path(__file__).resolve().parent
if len(sys.argv)!=2:
    sys.exit("usage: test-play-c11-monitor.py /path/to/dump.erofs")
src=here/'test-play-origin.py'
helpers=runpy.run_path(str(src))
root=Path.cwd()
check=helpers['inspect']
read=helpers['read_partition']
ko=helpers['tfa_module'](read(root,'vendor_dlkm'))
text,ops=check(ko,['tfa_dev_get_state','tfa_dev_stop'])
for at,marker in {0x16850:'tfaRunMute_v6',0x16888:'tfa98xx_powerdown_v6',0x16a00:'msleep_interruptible'}.items():
    assert ('%016x:  R_AARCH64_CALL26\t%s'%(at,marker)) in text
# Device specific switch on 0x66, 0x12 low nibble, off/operating/init.
for at,word in {0x170ec:'7101991f',0x17108:'52800241',0x17138:'12000d14',
        0x1718c:'34000974',0x17190:'7100269f',0x17198:'7100229f',
        0x169fc:'528000a0',0x16a9c:'7100533f',0x16afc:'7100533f'}.items():
    assert ops[at]==word,(hex(at),ops[at])
print('PASS C11 0x66 MANSTATE switch, mute, powerdown, 5ms / 20 poll bound',helpers['KO'])
helpers['IMAGES']['vendor']=helpers['VENDOR']
with tempfile.TemporaryFile() as f:
    f.write(read(root,'vendor'))
    f.seek(0)
    pal=subprocess.check_output([sys.argv[1],'--cat','--path=/lib64/libopluspal.so',
                         '/dev/fd/'+str(f.fileno())],pass_fds=(f.fileno(),))
assert sha256(pal).hexdigest()==helpers['PAL']
text,ops=check(pal,['_ZN19OplusSpeakerTfa98xx'+x for x in
             ['18checkSpeakerStatusEP6Streamjj','18getSpkDamageStatusEP6Streamjj','22updateCalibrationValueEv']])
for at,s in {0x118208:'mixer_get_ctl_by_name',0x118288:'mixer_ctl_get_value',0x1182c4:'extractCalibrationVal',
             0x118634:'mixer_ctl_get_value',0x118648:'mixer_ctl_get_value',0x118678:'extractCalibrationVal',
             0x1186a4:'extractCalibrationVal',0x11c12c:'getSpkDamageStatus',0x11bfe8:'getSpkInfoAndCheckFeedback',
             0x11c0fc:'setCmdReadyForSpkInfo',0x11d6bc:'setCmdAndGetResult'}.items():
    assert any(s in line and line.strip().startswith('%x:'%at) for line in text.splitlines())
for at,w in {0x11d604:'52900008',0x11d608:'72a011a8',0x11d610:'b81ec3a8',0x11d6a4:'d10043a3',
         0x11d6a8:'d10053a5',0x11d6ac:'52800104',0x11d6b0:'52800086',0x11d6c0:'34000240',
         0x11d708:'385f23a9',0x11d70c:'721f053f',0x11d714:'121f0128',
         0x11d72c:'53017d06',0x11d730:'371000c9',0x11d738:'2a060129',0x11d748:'321f00c6',
         0x11d750:'2a060108',0x11d754:'b9001aa8',0x11d790:'2a1f03e0'}.items():
    assert ops[at]==w,(hex(at),ops[at])
print('PASS C11 mixer/file selection, stereo damage on byte 2 bits 1 and 2, zero function result even when latched',helpers['PAL'])

class StereoDamage:
    """Only inspect a completed PAL-format result. Never authorizes playback."""
    def __init__(self,epoch):
        self.epoch=epoch
        self.fault=0
        self.last=0
    def consume(self,epoch,request,rc,output,sequence):
        if not epoch or self.epoch!=epoch or sequence<=self.last:
            return None
        if request!=bytes.fromhex('00808d00') or rc or len(output)!=8:
            return None
        self.last=sequence
        self.fault|=(output[2]>>1)&3
        return self.fault
q=bytes.fromhex('00808d00')
for v in range(256):
    x=StereoDamage(1)
    payload=bytes([255,255,v,255,255,255,255,255])
    expect=bool(v&2)+2*bool(v&4)
    for invalid in [payload[:i] for i in range(8)]+[payload+b'X']:
        assert x.consume(1,q,0,invalid,1) is None
    assert x.consume(1,q,-1,payload,1) is None
    assert x.consume(1,bytes(4),0,payload,1) is None
    assert x.consume(2,q,0,payload,1) is None
    assert x.consume(1,q,0,payload,1)==expect
    assert x.consume(1,q,0,bytes(8),1) is None
    assert x.consume(1,q,0,bytes(8),2)==expect
print('PASS 256 status bytes, faults retained, wrong epoch, duplicate, failed, malformed and truncated results')
