#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""C11 FastRPC, AMDB, GLINK and playback handoff. Host RAM only."""
from pathlib import Path
import argparse
import hashlib
import json
import os
import subprocess as sp
import sys
import tempfile

if not __debug__:
    sys.exit("assertions required")
here = Path(__file__).resolve().parent
root = here.parents[2]
pkg = root/'port-full74/device/package'
board = root/'work/board/pinned/UniXNU-ace6t-ios27/board/package'
fw = root/'work/plr110-fw-cache'
cli = argparse.ArgumentParser(description=__doc__)
cli.add_argument('--recipe', type=Path, help='Optional plr-touch/build.json to replay outside the build tree')
args = cli.parse_args()
for suffix, sha in (
        ('tx','081d21f6e322df95094d265a1b3267fd7631ae67c80b79448f2a81b79039398c'),
        ('rx','32fd5ab0135b1e4f537d532dd4771219859506a7e8c031d387aec0217cc6ec45')):
    assert hashlib.sha256((fw/'adsp'/f'libtfadsp_sb5_5_{suffix}.so').read_bytes()).hexdigest()==sha
assert hashlib.sha256((root/'device/live.dts').read_bytes()).hexdigest()=='0d43f123c5a81bd45ce327512caea994635daa6cc6bea59f0e534d1ba57b412b'
with tempfile.TemporaryDirectory(prefix='dsp-') as folder:
    tmp = Path(folder).resolve()
    stage = tmp/'stage'
    os.environ.update(PLR_PROJECT_ROOT=str(root),TMPDIR=str(tmp),CLANG_MODULE_CACHE_PATH=str(tmp/'cache'))
    sp.run([sys.executable,'-B',pkg.parent/'scripts/plr_peripherals.py','--stage-only',stage,'--ace',board],
           stdout=sp.DEVNULL,check=True)
    for h in ['PlrAdspRpc.hpp','PlrAdspTransport.hpp','PlrAudioRuntime.hpp','PlrAdspGrant.hpp','PlrPlayback.hpp']:
        assert (stage/h).read_bytes()==(pkg/h).read_bytes()
    generated = (stage/'Ace6tAdsp.cpp').read_text()
    for item in ['plraudio::transport.prepare(', 'plraudio::surveyRpc(', 'plraudio::transport.stop()',
                 'plrRouteHooks.poll=plraudio::progress']:
        assert generated.count(item)==1, item
    flags=['-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
           '-fno-sanitize-recover=all','-I',stage,'-I',board]
    for src,obj in [(stage/'QcomGlink.c','glink.o'),(board/'Adsp/ShengGpr.c','gpr.o')]:
        sp.run(['xcrun','clang','-std=c11',*flags,'-c',src,'-o',tmp/obj],check=True)
    sp.run(['xcrun','clang++','-std=c++17',*flags,here/'test-dsp.cpp',tmp/'glink.o',tmp/'gpr.o','-o',tmp/'test'],check=True)
    sp.run([tmp/'test',fw],cwd=tmp,check=True)
    if args.recipe:
        recipe = json.loads(args.recipe.read_bytes())
        r = next(row for row in recipe['records'] if Path(row['source']).name=='Ace6tAdsp.cpp')
        cmd = list(r['args'])
        assert '--target=arm64e-apple-ios18.6' in cmd and cmd[2:4]==[r['source'],'-o']
        assert not set(cmd)&{'-MF','-MD','-MMD','-save-temps','-MJ','-serialize-diagnostics'}
        obj=tmp/'adsp.o'
        cmd[2],cmd[4]=str(stage/'Ace6tAdsp.cpp'),str(obj)
        result=sp.run(cmd,cwd=Path(r['recipe']).parent,text=True,capture_output=True)
        assert not result.returncode and 'PlrAdsp' not in result.stderr,result.stderr
        symbols=sp.check_output(['xcrun','nm',obj])
        for name in (b'Rpc6attach',b'Rpc8dispatch',b'Manager6encode',b'Transport7receive',b'_qcom_glink_send'):
            assert name in symbols,name
        for name in (b'Sm8750ScmAssignMemory',b'Ace6tAudioDma',b'ace6t_audio_publish'):
            assert name not in symbols,name
        assert all(s in obj.read_bytes() for s in (b'PLR adspctl v1',b'libtfadsp_sb5_5_rx.so',b'libadsp_default_listener1_skel'))
        print('PASS arm64e iOS18.6',obj.stat().st_size,'bytes',result.stderr.count('warning:'),'warnings')
