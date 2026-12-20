#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build the playback call surface + generated service as a relocatable Mach-O.
Run from a PLR root after sourcing env.sh. Does not boot or publish a service.
"""
from pathlib import Path
import argparse
import tempfile
import os
import sys
import subprocess as sp
import json

if not __debug__:
    raise SystemExit('requires asserts')
root = Path.cwd()
pkg = root/'port-full74/device/package'
board = root/'work/board/pinned/UniXNU-ace6t-ios27/board/package'
cli = argparse.ArgumentParser(description=__doc__)
cli.add_argument('--recipe', type=Path, required=True)
args = cli.parse_args()
rows = json.loads(args.recipe.read_bytes())['records']
with tempfile.TemporaryDirectory(prefix='play-arm-') as directory:
    t = Path(directory).resolve()
    os.environ.update(PLR_PROJECT_ROOT=str(root),TMPDIR=str(t),CLANG_MODULE_CACHE_PATH=str(t/'cache'))
    stage=t/'stage'
    sp.run([sys.executable,'-B',pkg.parent/'scripts/plr_peripherals.py','--stage-only',stage,'--ace',board],
           check=True,stdout=sp.DEVNULL)
    for item in ('PlrAudioControl.hpp','PlrPlayback.hpp','PlrSpeakerProtection.hpp','PlrAudioPcm.hpp'):
        assert (pkg/item).read_bytes()==(stage/item).read_bytes()
    probe=stage/'play-call.cpp'
    probe.write_text(r"""
#include "PlrPlayback.hpp"
using namespace plraudio;
bool play_bind(Playback &p,const PlaybackBoard &board,uint64_t epoch) {
    return p.bind(epoch,board,PlaybackHal::kernel());
}
bool play_progress(Playback &p,Program &s,QcomGlink &l,QcomGlinkChannel *ch,
                   uint64_t epoch,uint64_t now,bool ready) {
    return p.progress(s,l,ch,epoch,now,ready);
}
bool play_receive(Playback &p,Program &s,uint64_t epoch,uint64_t now,
                  const uint8_t *wire,unsigned n) {
    return p.receive(s,epoch,now,wire,n);
}
""")
    objects=[]
    for src in (probe,stage/'Ace6tAudioService.cpp',stage/'QcomGlink.c',board/'Adsp/ShengGpr.c'):
        key='Ace6tAdsp.cpp' if src==probe else src.name
        row,=[r for r in rows if Path(r['source']).name==key]
        cmd=list(row['args'])
        assert cmd[2:4]==[row['source'],'-o']
        assert '--target=arm64e-apple-ios18.6' in cmd
        assert not set(cmd)&{'-MF','-MD','-MMD','-save-temps','-MJ','-serialize-diagnostics'}
        obj=t/(src.stem+'.o')
        cmd[2],cmd[4]=str(src),str(obj)
        cmd.extend(['-I'+str(stage),'-I'+str(board)])
        result=sp.run(cmd,cwd=Path(row['recipe']).parent,text=True,capture_output=True)
        assert not result.returncode,result.stderr
        assert not any('PlrPlayback.hpp:' in s or 'PlrSpeakerProtection.hpp:' in s
                       for s in result.stderr.splitlines() if 'warning:' in s),result.stderr
        print(src.name,obj.stat().st_size,result.stderr.count('warning:'),'warnings')
        objects.append(obj)
    must={b'_plr_audio_stage_period',b'_plr_audio_complete_period',b'_ace6t_audio_retire',
          b'_ace6t_audio_publish',b'_qcom_glink_send',b'_gpr_decode',b'_gpr_encode'}
    def imports(path):
        return set(sp.check_output(['xcrun','nm','-uj',path]).splitlines())
    undef=imports(objects[0])
    assert must<=undef,must-undef
    reloc=t/'play.o'
    sp.run(['xcrun','ld','-arch','arm64e','-platform_version','ios','18.6','18.6',
            '-r','-o',reloc,*objects],check=True)
    remain=imports(reloc)
    assert not remain&must,remain&must
    assert all(not x.startswith((b'_gpr_',b'_qcom_glink_',b'_plr_audio_',b'_ace6t_audio_'))
               for x in remain),remain
    print('PASS arm64e PLR playback + generated service + GLINK/GPR partial link',reloc.stat().st_size,
          'bytes;',len(remain),'remaining imports (not a kernel or owner)')
    kernel=args.recipe.resolve().parent.parent/'xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/mach.development.bcm2837.unstripped.noctf'
    if kernel.is_file():
        import hashlib
        names=set(sp.check_output(['xcrun','nm','-jU',kernel]).splitlines())
        ext=set(sp.check_output(['xcrun','nm','-gjU',kernel]).splitlines())
        print('Matching recipe kernel',hashlib.sha256(kernel.read_bytes()).hexdigest())
        assert remain<=ext,sorted(remain-ext)
        print('PASS partial link imports match kernel global definitions',len(remain))
