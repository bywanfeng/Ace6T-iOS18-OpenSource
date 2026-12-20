#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Run the ADSP grant consumer on host RAM. --local also pins C11 and builds ArmSmmu4K."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess
import tempfile

if not __debug__:
    raise SystemExit("assertions required")
here = Path(__file__).resolve().parent
root = here.parents[2]
pkg = root / 'port-full74/device/package'
smmu = root / 'work/board/pinned/ArmSmmu4K'
units = ['ArmSmmu4K'+s for s in ('','Context','Audit','Program','Streams','TableMemory')]


def verify_local():
    # MIT ArmSmmu4K@83969cd874503e65997ff7639f7dcf3d0a92cd17. Never edit pinned inputs.
    src = b''.join((smmu/f'{unit}.{ext}').read_bytes() for unit in units for ext in ('c','h'))
    assert hashlib.sha256(src).hexdigest() == 'a5407fd85f6507df332c8f8ee209b7eac23809c76b58f085f929e3a40609251b'
    dts = (root/'device/live.dts').read_bytes()
    assert hashlib.sha256(dts).hexdigest() == '0d43f123c5a81bd45ce327512caea994635daa6cc6bea59f0e534d1ba57b412b'
    text = dts.decode()
    apps = text.split('apps_smmu: apps-smmu@15000000 {',1)[1].split('};',1)[0]
    assert 'phandle = <0x23>' in apps and '0x15000000 0x00 0x100000>' in apps
    fast, after = text.split('qcom,glink-channels = "fastrpcglink-apps-dsp";',1)
    assert 'qcom,vmids = <0x16 0x25>' in fast[-256:]
    cb = after.split('compute-cb@2 {',1)[1].split('};',1)[0]
    assert 'reg = <0x04>' in cb and 'pd-type = <0x02>' in cb
    pcm = text.split('msm_audio_ion: qcom,msm-audio-ion {',1)[1].split('};',1)[0]

    def exact(node):
        cells = [int(n,16) for n in re.search(r'iommus = <([^>]+)>;',node)[1].split()]
        assert len(cells)==6 and cells[0]==cells[3]==0x23
        out = []
        for base, mask in (cells[1:3],cells[4:]):
            assert mask.bit_count()==1 and not base & mask
            out.extend([base, base | mask])
        return out
    assert exact(cb)==[0x1004,0x1084,0x1044,0x1064]
    assert exact(pcm)==[0x1001,0x1081,0x1041,0x1061]


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--local',action='store_true',help='Require local C.11 DT and pinned MIT ArmSmmu4K sources')
    args = cli.parse_args()
    with tempfile.TemporaryDirectory(prefix='domain-') as folder:
        tmp = Path(folder).resolve()
        env = dict(os.environ,TMPDIR=str(tmp),CLANG_MODULE_CACHE_PATH=str(tmp/'modules'))
        def run(*cmd):
            subprocess.run(cmd,cwd=tmp,env=env,check=True,timeout=90)
        flags = ['-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
                 '-fno-sanitize-recover=all','-fno-omit-frame-pointer']
        extra = []
        if args.local:
            verify_local()
            extra = ['-DPLR_DOMAIN_LOCAL','-I',smmu]
            for name in units:
                obj = tmp/f'{name}.o'
                run('xcrun','clang','-std=c11',*flags,'-c',smmu/f'{name}.c','-o',obj)
                extra.append(obj)
        run('xcrun','clang++','-std=c++17','-fno-rtti','-fno-exceptions',*flags,'-I',pkg,
            here/'test-domain.cpp',*extra,'-o',tmp/'domain')
        run(tmp/'domain')
        # Use a second process to test each outcome of the function-local one-shot.
        # Only select the kernel body. Do not pretend the host has an ARM64 ABI.
        header = (pkg/'PlrAdspGrant.hpp').read_text()
        guard = '#if defined(KERNEL) && defined(__arm64__)'
        assert header.count(guard)==1
        (tmp/'PlrAdspGrant.hpp').write_text(header.replace(guard,'#if defined(PLR_DOMAIN_WINDOW)'))
        run('xcrun','clang++','-std=c++17','-fno-rtti','-fno-exceptions',*flags,'-DPLR_DOMAIN_WINDOW',
            '-I',tmp,'-I',pkg,here/'test-domain.cpp','-o',tmp/'survey')
        for accessible in ('0','1'):
            run(tmp/'survey',accessible)


if __name__=='__main__':
    main()
