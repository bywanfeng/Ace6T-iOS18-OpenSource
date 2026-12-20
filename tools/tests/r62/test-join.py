#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Queue-only regression, original vs staged RX matcher. No radio, data or key material."""
from pathlib import Path
from hashlib import sha256
import os, runpy, subprocess as sp, tempfile
if not __debug__:
    raise SystemExit('assertions required')
HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[2]
SCRIPTS=ROOT/'port-full74/device/scripts'
BOARD=ROOT/'work/board/pinned/UniXNU-ace6t-ios27/board/package'
adapter=runpy.run_path(str(SCRIPTS/'plr_join.py'))['adapt']
def portion(s,a,b):
    x=s.index(a)
    return s[x:s.index(b,x)]
src=(BOARD/'Ace6tWifiProbe.cpp').read_text()
adapted=adapter(src)
assert sha256(src.encode()).hexdigest()=='b89136f84c92fd34a88d719e4ee191bebaa607f98d7fc65eb7aab4bd4dd0d0ee'
assert adapted.count('if (!htc.sendEapol(')==2
assert adapted.count('htc.sampleReo(')==2 and 'PLR joinrx v1 ' in adapted
# Standard association verification and frame production are unchanged.
for a,b in [('                if (third.length','                third.length = 0;'),
            ('    void receiveEthernet(', '    // Per-attempt counters only.')]:
    before=portion(src,a,'    void sampleReo(' if a.startswith('    void receive') else b)
    assert portion(adapted,a,b).strip()==before.strip()
try:
    adapter(adapted)
except ValueError:
    pass
else:
    raise AssertionError('duplicate application')
with tempfile.TemporaryDirectory() as t:
    out=Path(t)
    env=dict(os.environ,PYTHONDONTWRITEBYTECODE='1',PLR_PROJECT_ROOT=str(ROOT),PLR_MPSS_CLIENT='1')
    report=sp.check_output([os.sys.executable,'-B',SCRIPTS/'plr_peripherals.py','--stage-only',out/'prod'],
           cwd=ROOT,env=env,text=True)
    stage=(out/'prod/Ace6tWifiProbe.cpp').read_text()
    digest=sha256(stage.encode()).hexdigest()
    assert report.splitlines().count('  Ace6tWifiProbe.cpp: '+digest)==1
    # The final stage must retain the real verification path and both
    # frame payload builders. Only reservation and dispatch are changed.
    for a,b in [('                if (third.length','                third.length = 0;'),
                ('            static uint8_t second[','            unsigned stationM2 ='),
                ('            static uint8_t fourth[','            cc_clear(sizeof(digest), digest);')]:
        assert portion(src,a,b)==portion(stage,a,b)
    prefix='        uint8_t frame[kEtherHeader + Bytes];'
    assert portion(src,prefix,'        if (m4)')==portion(stage,prefix,'        // A late completion')
    assert stage.count('if (!htc.sendEapol(')==stage.count('htc.sendEapol(')==2
    for packet in ('second','fourth'):
        gate=portion(stage,'if (!htc.sendEapol(mac, bss.bssid, '+packet, '            }')
        assert 'return EAGAIN;' in gate
        if packet=='fourth': assert 'cc_clear(sizeof(gtk), gtk);' in gate
    assert 'constexpr unsigned kTxEntries = 32;' in stage
    assert 'kTxSlotBytes = 2048;' in stage
    header=portion(stage,'struct EapolKey {','EapolKey workerEapol')
    old=portion(src,'    void sampleReo(','    uint32_t reoCounts()')
    new=portion(stage,'    void sampleReo(', '    uint32_t reoCounts()')
    assert new==portion(adapted,'    void sampleReo(', '    uint32_t reoCounts()')
    tx=portion(stage,'    unsigned plrDataSlot(', '    void flushTxDoorbell(')
    tx+=portion(stage,'    unsigned readTclTail()', '    template <typename Poll>')
    assert portion(adapted,'    bool sendEapol(', '    template <typename Poll>') in tx
    helpers=portion(stage,'uint16_t le16(', 'void observeWlanDebug(')
    helpers+=portion(stage,'void putLittle(', 'struct WlfwTlvWriter')
    helpers+=portion(stage,'void putNetwork16(', 'uint16_t ipChecksum(')
    (out/'join.inc').write_text(helpers+header+'\nstruct Original:Ring {\n'+old+'};\nstruct Current:Ring {\n'+tx+new+'};\n')
    print('staged Ace6tWifiProbe.cpp SHA-256',digest,flush=True)
    sp.run(['xcrun','clang++','-std=c++17','-O1','-Wall','-Wextra','-Werror',
            '-fsanitize=address,undefined','-fno-sanitize-recover=all','-I',t,
            HERE/'test-join.cpp','-o',out/'test'],check=True)
    sp.run([out/'test'],check=True)
