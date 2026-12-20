#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Bounded extraction of R60 kernel crash samples. --archives uses only xnu.log."""
from pathlib import Path
import argparse
import io
import json
import runpy
import tempfile
import tracemalloc

root = Path(__file__).resolve().parents[3]
full = root / 'work/full74'
trap = runpy.run_path(str(full/'plrtrap.py'))
boot = runpy.run_path(str(full/'bootresult.py'))
run = runpy.run_path(str(root/'tools/check-plr-run.py'))
Observer = trap['TrapObserver']


def sample(n=1,pid=11,pc=0x25310ba18,slide=0x4000,ret=0x25310ba1c):
    pc,ret = pc+slide,ret+slide
    return (f'PLR SB trap n={n} pid={pid} pc={pc:x} lr={ret:x} base=100004000 cacheSlide={slide:x} '
            f'frames=2 err=14 trunc=1 bt={pc:x},{ret:x},0,0').encode()


def start(pid=11):
    return f'PLR exec {pid} SpringBoard'.encode()


def end(pid=11,status=5):
    return f'PLR exit request {pid} SpringBoard wait-status={status:x}'.encode()


def lines(*values):
    return b''.join(v+b'\r\n' for v in values)


def test_lifecycle():
    o=Observer()
    o.feed(start(),offset=1)
    o.feed(end(),offset=101)
    o.feed(sample(),offset=201)
    o.feed(start())
    o.feed(end(status=0x85))
    o.feed(sample(2,slide=0x8000))
    o.feed(end(99))
    o.feed(sample(3,99))
    o.feed(end(77))
    o.feed(sample(4,88))
    o.feed(end())
    o.feed(start())
    o.feed(sample(5))
    o.feed(end())
    o.feed(end())
    o.feed(sample(6))
    o.feed(end())
    o.feed(b'QCOM USB LOSS overflow=1 contention=0 transport=0')
    o.feed(sample(7))
    o.feed(end())
    o.feed(b'PLR exec 11 Preferences')
    o.feed(sample(8))
    o.feed(start())
    o.feed(end(status=6))
    o.feed(sample(9))
    o.feed(sample(9))
    o.feed(sample(1))
    r=o.report()
    assert r['samples']==9 and r['issues']=={'nonmonotonic':2}
    assert r['associations']=={'exec_exit_pid_sequence':2,'exit_pid_only':1,
            'pid_mismatch':1,'ambiguous_exit':1,'unpaired':4}
    a,b,c,d=r['first']
    assert a['generation']==1 and b['generation']==2 and not c['generation']
    assert [a[k] for k in ('exec_offset','exit_offset','offset')]==[1,101,201]
    assert a['stack']=='partial' and a['error']==14 and a['truncated'] and len(a['addresses'])==2
    a['addresses'].clear()
    assert len(o.report()['first'][0]['addresses'])==2
    o.feed(None)
    o.feed(sample())
    assert o.report()['samples']==10


def test_bad():
    o=Observer()
    genuine=sample()
    for row in [b'FXLOG 0.1 SpringBoard[11] '+genuine,b'FXUI v2 payload '+genuine,
                b'PLR arbitrary '+genuine,b' '+genuine,b'FXLOG '+start(),b'FXUI '+end()]:
        o.feed(row)
    assert o.report()['samples']==0 and not o.report()['issues']
    for row in [genuine+b' extra', genuine+b'\r\n'+end(), genuine.replace(b'frames=2', b'frames=3'),
                genuine.replace(b'frames=2', b'frames=1'),genuine.replace(b'pid=11',b'pid=0'),
                genuine.replace(b'pc=25310fa18',b'pc=25310fa1c'),genuine.replace(b'bt=',b'bt=0,'),
                genuine.replace(b'lr=25310fa1c',b'lr=25310fa1d'),genuine.replace(b'err=14',b'err=9999'),
                genuine.replace(b'base=100004000',b'base=ffffff800000'),sample(17),
                sample(0),genuine+b'FXUI',sample(0x100000000)]:
        o.feed(row)
    o.feed(genuine,damaged=True)
    o.feed(genuine+b'X'*300)
    r=o.report()
    assert r['samples']==0 and r['issues']=={'malformed':14,'damaged':2}, r
    o.feed(b'PLR SB trap n=1 pid=11 pc=0 lr=0 base=0 cacheSlide=0 frames=0 err=22 trunc=1 bt=0,0,0,0')
    o.feed(b'PLR SB trap n=2 pid=11 pc=100004000 lr=0 base=100000000 cacheSlide=0 frames=0 err=11 trunc=1 bt=0,0,0,0')
    assert [x['stack'] for x in o.report()['first']]==['no_pc','pc_only']


def test_text():
    o=Observer()
    for n,slide in enumerate([0x4000,0x8000,4,0x20001000],1):
        o.feed(sample(n,slide=slide))
    o.feed(sample(5,pc=0x100003ffc,ret=0x100003ffc))
    r=o.report()
    assert r['text_mapping']=='unverified'
    fail={'build':'wrong','product':'iPhone15,3'}
    trap['annotate'](r,fail,[])
    assert r['text_mapping']=='unverified'
    if (full/'evidence/rehearsal-44/text-ranges.json').is_file():
        catalog=boot['cache_catalog']()
    else:
        catalog=({'build':'22G100','product':'iPhone15,3','max_slide':0x20000000,
                  'ranges':[[0x253109350,0x253116ab8,'LockedContentServices']]},[0x253109350])
    trap['annotate'](r,*catalog)
    assert r['cache_pc_samples']=={'0x25310ba18':2}
    a,b,c,d=r['first']
    assert a['pc_text']['image']=='LockedContentServices'
    assert a['pc_text']['kind']=='saved_pc' and a['lr_text']['kind']=='call_site_candidate'
    assert a['frames_text'][0]['cache_pc']==a['frames_text'][1]['cache_pc']=='0x25310ba18'
    assert not c['pc_text'] and not d['pc_text']
    assert not r['recent'][0]['pc_text'] and not r['recent'][0]['lr_text']
    assert 'pc_text' not in o.report()['first'][0]


def test_bounded():
    o=Observer()
    tracemalloc.start()
    for i in range(1,10001):
        n=i if i<=16 else 16+4*(i-16)
        o.feed(sample(n,pid=i,pc=0x180000000+4*i))
    r=o.report()
    peak=tracemalloc.get_traced_memory()[1]
    tracemalloc.stop()
    assert r['samples']==10000 and r['max_sample_counter']==n
    assert len(r['first'])==4 and len(r['recent'])==12 and r['omitted']==9984
    assert len(r['pc_samples'])==64 and r['pc_samples_over_limit']==9936
    assert peak<2*1024*1024 and len(json.dumps(r))<24000,peak
    print('PASS retained bounds and sparse sample counter, 10000 observations, peak bytes',peak)


def test_wire(tmp):
    # An exact outer line quoted in a user message is never a kernel exit.
    prefix=b'FXUI v2 us=100 src=2 pid=11 n=1 type=400 mt=ab tid=1f lv=2 i=0 end=1 z=00 '
    leading=lines(b'FXLOG 1.5 SpringBoard[11] '+sample(), prefix+sample(), b'FXLOG 1.6 SpringBoard[11] '+end())
    assert len(prefix+sample())<=254
    payload=leading+lines(start(),end(),sample())
    first_offset=payload.index(b'PLR SB trap',len(leading))
    data=payload+lines(b'PLR SB trap malformed',sample(2)+b'x'*70000)+sample(3)
    p=tmp/'xnu.log'
    p.write_bytes(data)
    for suffix in (b'', lines(*([b'PLR exec 3 CommCenter']*5000))):
        p.write_bytes(payload+suffix)
        r=boot['inspect_xnu'](p)['springboard_traps']
        assert r['samples']==r['sigtrap_exit_requests']==1 and r['first'][0]['offset']==first_offset
        assert r['first'][0]['association']=='exec_exit_pid_sequence'
    p.write_bytes(data)
    result=run['summarize'](io.BytesIO(data),b'')
    assert result['observations']['ui_trap']==1
    for r in [boot['inspect_xnu'](p)['springboard_traps'],result['springboard_traps']]:
        assert r['samples']==r['sigtrap_exit_requests']==1 and r['issues']=={'malformed':1,'damaged':2},r
    # A copied legacy worker, including one loaded via runpy without a sibling
    # plrtrap.py, must preserve the old boot result and remain usable.
    independent=tmp/'bootresult.py'
    independent.write_bytes((full/'bootresult.py').read_bytes())
    assert runpy.run_path(str(independent))['inspect_xnu'](p)['bytes']==len(data)
    (tmp/'plrtrap.py').write_bytes((full/'plrtrap.py').read_bytes())
    assert runpy.run_path(str(independent))['inspect_xnu'](p)['springboard_traps']['samples']==1


def test_archives():
    records=[(root/'work/full74/out/9cd56ad020ba9e18/xnu.log',0),
             (root/'work/r59-scratch/device-9cd56ad020ba9e18/late-cdc-20261220-060840/xnu.log',5)]
    for p,count in records:
        with p.open('rb') as f:
            r=run['summarize'](f,b'')['springboard_traps']
        assert r==boot['inspect_xnu'](p)['springboard_traps']
        assert r['sigtrap_exit_requests']==count and not r['samples']
    print('PASS local R59 early and late logs. Late has five requests and no R60 stack records')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archives',action='store_true')
    options=parser.parse_args()
    test_lifecycle()
    test_bad()
    test_text()
    test_bounded()
    with tempfile.TemporaryDirectory() as d:
        test_wire(Path(d))
    if options.archives:
        test_archives()
    print('PASS host trap lifecycle, damaged lines, quoted FXUI/FXLOG, catalog scope and standalone copy')
