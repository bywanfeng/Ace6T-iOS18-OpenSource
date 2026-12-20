#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline R60 audio policy regression. --target replays the existing iOS recipe."""
import argparse
import json
import os
from pathlib import Path
import subprocess as sp
import sys
import tempfile

root = Path(__file__).resolve().parents[3]
device = root / 'port-full74/device'
ace = root / 'work/board/pinned/UniXNU-ace6t-ios27/board/package'
default = root / 'port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree/build/plr-touch/build.json'


def target(recipe, tmp, source):
    record = next(r for r in json.loads(recipe.read_text())['records']
                  if r['source'].endswith('/Ace6tAdsp.cpp'))
    args = list(record['args'])
    assert args[2] == record['source'] and args[3] == '-o' and args[4].endswith('/Ace6tAdsp.o')
    assert '--target=arm64e-apple-ios18.6' in args
    assert not set(args) & {'-MF','-MD','-MMD','-save-temps','-MJ','-serialize-diagnostics'}
    obj = tmp / 'Ace6tAdsp.o'
    args[2], args[4] = str(source), str(obj)
    proc = sp.run(args, cwd=Path(record['recipe']).parent, text=True, capture_output=True)
    if proc.returncode:
        raise RuntimeError(proc.stderr)
    assert 'PlrAudioDiagnostic.hpp:' not in proc.stderr
    symbols = sp.check_output(['xcrun','nm','-uj',obj], text=True)
    for name in ('_SecureDTGetProperty','_SecureDTLookupEntry','_qcom_glink_channel',
                 '_gpr_spf_receive','plr_motion_open','ace6t_wifi_survey_start',
                 '_Sm8750ScmPasAuthAndReset'):
        assert name in symbols, name
    for name in ('Sm8750ScmAssignMemory','ArmSmmu4K','ace6t_audio_publish','ace6t_audio_period'):
        assert name not in symbols, name
    image = obj.read_bytes()
    for marker in (b'PLR audio v1 phase=', b'assign=0 audio_dma=0 play=0',
                   b'fastrpcglink-apps-dsp', b'AudioPdHeap', b'ACE6T_ADSP amplifier probe mode=',
                   b'ACE6T_ADSP release WPSS stage='):
        assert marker in image, marker
    for marker in (b'ace6t-adsp-protection', b'ace6t-adsp-speaker-graph', b'libtfadsp_sb5_5',
                   b'PLR audio HAL maps=', b'libadsp_default_listener1_skel'):
        assert marker not in image, marker
    print('PASS arm64e iOS18.6 ADSP object, bytes=%d warnings=%d' %
          (len(image), proc.stderr.count('warning:')))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--target', action='store_true')
    parser.add_argument('--recipe', type=Path, default=default)
    options = parser.parse_args()
    os.environ['PLR_PROJECT_ROOT'] = str(root)
    sys.path.insert(0, str(device/'scripts'))
    from plr_peripherals import stage_peripherals
    with tempfile.TemporaryDirectory(prefix='audio-') as folder:
        tmp = Path(folder).resolve()
        stage = tmp / 'stage'
        meta = stage_peripherals(ace,stage)
        assert 'PlrAudioDiagnostic.hpp' in meta['adapted'] and 'plr_audio.py' in meta['sources']
        source = stage/'Ace6tAdsp.cpp'
        text = source.read_text()
        assert text.count('maintainMotion(bus);')==2
        assert text.count('startPendingWifi();')>=2
        assert text.count('qcom_glink_send(')==1 and 'gpr_spf_next(&apm, packet)' in text
        assert 'queryApm(bus, !sensorsOnly);' in text and 'queryApm(bus);' in text
        assert 'probeAmplifiers(db, rsc, amplifierProbe >= 2, amplifierReset.pins)' in text
        assert 'AMPE stays off' in text and 'wake' in text
        assert 'qcom_glink_channel(&link, "fastrpcglink-apps-dsp", 128, 4' in text
        assert '&passive, nullptr, 0);' in text
        for forbidden in ('assign(true)', 'dma.open(', 'rpc.start()', 'probeTfaRpc(',
                          'probeSpeakerPcm(', 'probeSpeakerGraph(', 'probeProtectedSpeaker('):
            assert forbidden not in text, forbidden
        flags=['-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
               '-fno-sanitize-recover=all','-I'+str(stage),'-I'+str(ace/'Adsp')]
        sp.run(['xcrun','clang',*flags,'-c',ace/'Adsp/QcomGlink.c','-o',tmp/'glink.o'], check=True)
        sp.run(['xcrun','clang++','-std=c++17',*flags,Path(__file__).with_suffix('.cpp'),
                tmp/'glink.o','-o',tmp/'audio'],check=True)
        sp.run([tmp/'audio'],check=True)
        if options.target:
            target(options.recipe,tmp,source)


if __name__ == '__main__':
    main()
