#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline PLR audio test. Uses the pinned board and local calibration cache."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess as sp
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
DEVICE = ROOT / 'port-full74/device'
BOARD = ROOT / 'work/board/pinned/UniXNU-ace6t-ios27/board/package'
CACHE = ROOT / 'work/plr110-fw-cache/tfa'
sys.path.insert(0, str(DEVICE/'scripts'))
sys.dont_write_bytecode = True
from plr_acdb import files
from plr_peripherals import stage_peripherals


def hal_target(tmp):
    def sdk(name):
        return Path(sp.check_output(['xcrun','--sdk',name,'--show-sdk-path'],text=True).strip())
    ca = tmp / 'CoreAudio'
    ca.mkdir()
    headers = sdk('macosx')/'System/Library/Frameworks/CoreAudio.framework/Headers'
    for name in ('AudioServerPlugIn.h','AudioHardwareBase.h','AudioHardware.h'):
        (ca/name).symlink_to(headers/name)
    source = BOARD.parent/'hal'
    path = tmp/'Ace6tAudio'
    sp.run(['xcrun','clang','-target','arm64e-apple-ios18.0','-isysroot',sdk('iphoneos'),
            '-I',tmp,'-I',BOARD,'-O2','-g0','-Wall','-Wextra','-Werror','-bundle','-fvisibility=hidden',
            '-framework','AudioToolbox','-framework','CoreFoundation','-framework','IOKit',
            source/'Ace6tAudioPlugIn.c',source/'Ace6tSpeakerProtectionUnit.c','-o',path], check=True)
    assert 'arm64e' in sp.check_output(['xcrun','lipo','-archs',path],text=True)
    print('Pinned Ace6tAudio arm64e bundle linked',path.stat().st_size,'bytes, temporary only')


def target(recipe, out, stage):
    records = json.loads(recipe.read_bytes())['records']
    for name in ('Ace6tAdsp', 'Ace6tAudioService'):
        r = next(r for r in records if Path(r['source']).name == name + '.cpp')
        args = list(r['args'])
        assert '--target=arm64e-apple-ios18.6' in args and args[2:4] == [r['source'], '-o']
        assert not set(args) & {'-MF','-MD','-MMD','-save-temps','-MJ','-serialize-diagnostics'}
        obj = out / (name + '.o')
        args[2], args[4] = str(stage / (name + '.cpp')), str(obj)
        p = sp.run(args, cwd=Path(r['recipe']).parent, text=True, capture_output=True)
        if p.returncode:
            raise RuntimeError(p.stderr)
        assert not any(k in p.stderr for k in ('PlrAudioPcm.hpp:', 'PlrAudioRoute.hpp:')), p.stderr
        data = obj.read_bytes()
        undef = sp.check_output(['xcrun', 'nm', '-uj', obj])
        defs = sp.check_output(['xcrun', 'nm', '-gj', obj])
        assert not any(x in undef for x in (b'Sm8750ScmAssignMemory',b'ArmSmmu4K',b'ace6t_audio_publish',
                                             b'plr_audio_stage_period',b'plr_audio_complete_period'))
        if name == 'Ace6tAdsp':
            assert all(x in data for x in (b'PLR aroute v1',b'PLR acredit v1',b'plr110-speaker-cal.bin',
                                           b'assign=0 audio_dma=0 play=0'))
            assert all(x in undef for x in (b'_gpr_encode',b'_gpr_decode',b'_sheng_fw_read',b'plr_motion_poll'))
            assert b'libtfadsp' not in data
        else:
            assert all(x in defs for x in (b'_plr_audio_stage_period', b'_plr_audio_complete_period'))
            assert b'_ace6t_audio_complete\n' not in defs
        print(name,'arm64e iOS18.6 bytes',len(data),'sha256',hashlib.sha256(data).hexdigest(),
              'warnings',p.stderr.count('warning:'))


def main():
    if not __debug__:
        raise SystemExit('Assertions must be enabled')
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--recipe', type=Path, help='Also compile both arm64e units with plr-touch/build.json')
    opt = cli.parse_args()
    os.environ['PLR_PROJECT_ROOT'] = str(ROOT)
    assert len(files(CACHE)) == 5
    with tempfile.TemporaryDirectory(prefix='test-audio-') as folder:
        tmp = Path(folder).resolve()
        os.environ.update(TMPDIR=str(tmp), CLANG_MODULE_CACHE_PATH=str(tmp/'cache'))
        stage = tmp/'stage'
        meta = stage_peripherals(BOARD,stage)
        for name in ('PlrAudioPcm.hpp','PlrAudioRoute.hpp','PlrAudioDiagnostic.hpp',
                     'Ace6tAudioService.cpp','Ace6tAdsp.cpp'):
            assert meta['adapted'][name] == hashlib.sha256((stage/name).read_bytes()).hexdigest()
        adsp = (stage/'Ace6tAdsp.cpp').read_text()
        audio = (stage/'Ace6tAudioService.cpp').read_text()
        assert adsp.count('qcom_glink_send(') == 1 and 'gpr_spf_next(&apm, packet)' in adsp
        assert all(x not in adsp for x in ('dma.open(', 'ace6t_audio_publish', 'rpc.start(', 'assign(true)'))
        assert 'BUILD133_AUDIO_GAIN_12DB' not in audio and 'kIOReturnExclusiveAccess' in audio
        if opt.recipe:
            target(opt.recipe, tmp, stage)
        mix = (BOARD.parent/'hal/Ace6tAudioPlugIn.c').read_text()
        (tmp/'mix.inc').write_text(mix[mix.index('static inline int16_t toS16('):mix.index('static OSStatus EndIOOperation(')])
        flags = ['-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
                 '-fno-sanitize-recover=all','-I',stage,'-I',BOARD,'-I',tmp]
        sp.run(['xcrun','clang','-std=c11',*flags,'-c', BOARD/'Adsp/ShengGpr.c','-o',tmp/'gpr.o'],check=True)
        sp.run(['xcrun','clang','-std=c11',*flags,'-c',HERE/'test-audio-hal.c','-o',tmp/'mix.o'],check=True)
        start = adsp.index('plraudio::route::Plan plrRoute;')
        (tmp/'worker.inc').write_text(adsp[start:adsp.index('int runAdsp()',start)])
        # Exercise the actual generated request, ring and retirement methods.
        start = audio.index('IOReturn request(')
        stop = audio.index('\n}\n}',start)+2
        (tmp/'service.inc').write_text(audio[start:stop]+'\n'+audio[audio.index('extern "C" bool plr_audio_stage_period'):])
        sp.run(['xcrun','clang++','-std=c++17',*flags,HERE/'test-audio.cpp',tmp/'gpr.o',tmp/'mix.o','-o',tmp/'host'],check=True)
        sp.run([tmp/'host',CACHE],check=True)
        if opt.recipe:
            hal_target(tmp)


if __name__ == '__main__':
    main()
