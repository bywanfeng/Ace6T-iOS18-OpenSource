#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Verify fixed PLR110 C.11 OTA audio evidence, without touching live storage.

From the project directory after source env.sh, use work/venv/bin/python -B.
--dump-erofs requires a local dump.erofs with --cat support, e.g. erofs-utils
v1.9.4. Its only input is an unlinked temporary copy of the pinned vendor
image. Never accepts a calibration path. No mount or executable from the OTA.
"""
from hashlib import sha256
from pathlib import Path
from struct import unpack_from as u
import argparse
import os
import re
import subprocess
import sys
import tempfile

if not __debug__:
    sys.exit("assertions required")
root = Path.cwd()
sys.path.insert(0, str(root/'tools'))
from plr_c11_memory import read_partition, IMAGES

KO = '2ad89706ef423571687a82f40c7789699fe1638646e67cbe384d0776cf49ae21'
PAL = '7a7dac7ef21611276909e567e66a82d967e57e4c95e50db72484556f5285d9cd'
VENDOR = (484925440, 'ec08924c8d818c9f5d33ffb79f2c5b93e3c795dec554c614bc3b6d5c143df52b')


def tfa_module(fs):
    # C11-specific ext4 layout also checked by tools/plr_ipa.py.
    assert len(fs) == IMAGES['vendor_dlkm'][0]
    assert u('<H',fs,1080)[0] == 0xef53 and u('<I',fs,1048)[0] == 2
    assert u('<I',fs,1064)[0] == u('<H',fs,1112)[0] == 256 and not u('<H',fs,1278)[0]

    def inode(number):
        group,index = divmod(number-1,256)
        base = u('<I',fs,4096+32*group+8)[0]*4096 + index*256
        size, = u('<I', fs, base+4)
        assert 0 < size <= 1024*1024
        buf = bytearray()
        def extents(pos, expected):
            magic,count,cap,depth = u('<4H',fs,pos)
            assert magic == 0xf30a and 0 < count <= cap <= (4 if pos==base+40 else 340)
            assert depth in (0,1) and (expected is None or expected==depth)
            for j in range(count):
                offset=pos+12+12*j
                if depth:
                    logical,block,hi,_=u('<IIHH',fs,offset)
                    assert count==1 and not logical and not hi and 0 < block < len(fs)//4096
                    extents(block*4096,0)
                else:
                    logical,n,hi,block = u('<IHHI',fs,offset)
                    assert not hi and 0<n<=256 and block>0 and (block+n)*4096<=len(fs)
                    at=logical*4096
                    assert len(buf)<=at<size and at+n*4096 < size+4096
                    buf.extend(bytes(at-len(buf)))
                    buf.extend(fs[block*4096:(block+n)*4096])
        extents(base+40,None)
        assert len(buf)>=size
        return bytes(buf[:size])

    item=2
    for label in (b'lib',b'modules',b'oplus_audio_tfa98xx_v6.ko'):
        folder=inode(item)
        hits=[]
        at=0
        while at<len(folder):
            ino,n,chars=u('<IHB',folder,at)
            assert 8+chars<=n<=4096-at%4096 and at+n<=len(folder)
            if ino and folder[at+8:at+8+chars]==label:
                hits.append(ino)
            at+=n
        item,=hits
    out=inode(item)
    assert len(out)==425672 and sha256(out).hexdigest()==KO
    return out


def inspect(elf,symbols):
    objdump=os.environ['PLR_CLANG_BIN']+'llvm-objdump'
    text=subprocess.check_output([objdump,'-dr','--disassemble-symbols='+','.join(symbols),'-'],
                                 input=elf).decode()
    lines={int(at,16):op for at,op in re.findall(r'^\s*([0-9a-f]+):\s+([0-9a-f]{8})\s',text,re.M)}
    return text,lines


def module_checks():
    elf=tfa_module(read_partition(root,'vendor_dlkm'))
    shoff,=u('<Q',elf,40)
    stride,count,names=u('<HHH',elf,58)
    def section(i):
        pos,n=u('<QQ',elf,shoff+i*stride+24)
        assert pos+n<=len(elf)
        return elf[pos:pos+n]
    labels=section(names)
    ro,=[section(i) for i in range(count)
         if labels.startswith(b'.rodata\0',u('<I',elf,shoff+i*stride)[0])]
    text,ops=inspect(elf,['tfa_dev_probe','tfa_set_query_info','tfa_dev_mtp_get','tfa986x_tfa_status'])
    assert '.rodata+0x6ad0' in text and 'R_AARCH64_CALL26\ttfa986x_ops' in text
    assert 0xe91c+4*ro[0x6ad0+0x66-0x12]==0xea08
    # Dispatch low revision byte 66 to the 986x branch. The doubleword
    # stores 1 into both the +0x158 and +0x15c fields. mtp_get returns
    # zero immediately if +0x15c is nonzero. Inspect status polarities too.
    expected={0xe8f4:'12001c28',0xe8f8:'51004909',0xe910:'3869690b',0xe914:'8b0b094a',
              0xea10:'b20003ea',0xea24:'f900ae6a',0x174fc:'2a1f03f3',0x17508:'b9415c08',
              0x17510:'34000188',0x17528:'2a1303e0',0x1a108:'540002a0',0x1a11c:'54000200',
              0x1a130:'54000160',0x1a144:'540000c1',0x1a158:'540000a0'}
    assert all(ops.get(i)==op for i,op in expected.items())
    print('PASS C11 9866 status polarity, OTP dispatch and MTP zero path',KO,flush=True)


def pal_checks(dump):
    assert 'vendor' not in IMAGES
    IMAGES['vendor']=VENDOR
    try:
        image=read_partition(root,'vendor')
    finally:
        del IMAGES['vendor']
    with tempfile.TemporaryFile() as f:
        assert f.write(image)==len(image)
        del image
        f.seek(0)
        elf=subprocess.check_output([dump,'--cat','--path=/lib64/libopluspal.so',
                                     '/dev/fd/'+str(f.fileno())],pass_fds=(f.fileno(),))
    assert len(elf)==1525496 and sha256(elf).hexdigest()==PAL
    assert elf[0x258f4:0x258f9]==b'%10d\0'
    assert elf.startswith(b'/mnt/vendor/persist/media/tfa_cali.bin\0',0x2c02f)
    assert elf.startswith(b'/mnt/vendor/persist/media/tfa_cali_f0.bin\0',0x2b6c8)
    keys=('21extractCalibrationValEPiPKci','19storeCalibrationValEPjbPKci',
          '15validateReAndF0EPjPiS0_S1_','22updateCalibrationValueEv','19calibrationInfoInitEv')
    text,ops=inspect(elf,['_ZN19OplusSpeakerTfa98xx'+s for s in keys])
    for call in ('fscanf','fprintf','fseek'):
        assert '<'+call+'@plt>' in text
    # Identical %10d read and write stride, both open interval comparisons,
    # Q16 resistance and file-mode Q11 frequency. Legacy F0 limits remain
    # distinct from the V2 hardware query and from the narrower MTP range.
    expected={0x1188c0:'52800148',0x1188dc:'94014591',0x118968:'9123d021',0x118974:'94014571',
              0x120cd8:'9123d2f7',0x120cdc:'d2c0015b',0x120cf0:'9401248c',0x120d04:'94012493',
              0x118324:'540001e9',0x118330:'540001a2',0x11833c:'53103cc8',0x1186c4:'531550ca',
              0x120798:'54000249',0x1207a4:'1a9f27e8',0x1207c8:'54000329',0x1207d4:'1a9f27e8',
              0x117840:'d28012ca',0x117844:'f2c0ed8a'}
    assert all(ops.get(i)==op for i,op in expected.items())
    print('PASS C11 PAL calibration file layout, branch boundaries, Q16 and Q11',PAL)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dump-erofs',type=Path)
    args=parser.parse_args()
    module_checks()
    if args.dump_erofs:
        pal_checks(args.dump_erofs.resolve(strict=True))
    else:
        print('SKIP PAL requires --dump-erofs')
