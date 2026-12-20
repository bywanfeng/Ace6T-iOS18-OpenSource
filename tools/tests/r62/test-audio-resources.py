#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read-only PLR110 audio audit. No device access, mounts, firmware execution or signing.

--archive takes a full74 nonce directory, repeat for another image.
--build checks this checkout's current staging separately, even without an image.
An exit status of zero validates evidence consistency only, never a DMA grant.
"""
import argparse
import hashlib
import json
from pathlib import Path
import plistlib
import re
import runpy
import sys

if not __debug__:
    raise SystemExit('Assertions are required')
sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
WORK = ROOT/'work/full74'
DEVICE = ROOT/'port-full74/device'
BOARD = ROOT/'work/board/pinned/UniXNU-ace6t-ios27/board'
sys.path[:0] = [str(WORK),str(DEVICE/'scripts'),str(ROOT/'work/mu-panel/provider')]
import audit as fv
import plrloader
from plr_acdb import TABLE
from plr_addon_verify import entries
payload = runpy.run_path(str(ROOT/'tools/check-plr-cellular.py'))['read_payload']
adt = runpy.run_path(str(HERE.parent/'r60/test-radio-map.py'))['adt_check']
vad = 'audio-tunings/AID0/VAD/graph_configurations.plist'
bounds = (0xbbd40000, 0xc2240000)


def digest(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f,'sha256').hexdigest()


def read(path):
    return json.loads(path.read_bytes())


def fixed():
    dts = ROOT/'device/live.dts'
    dma = BOARD/'package/Adsp/Ace6tAudioDma.h'
    rpc = BOARD/'package/Adsp/Ace6tAudioFastRpc.h'
    hal = BOARD/'hal/Ace6tAudioPlugIn.c'
    abi = BOARD/'package/Ace6tAudioAbi.h'
    for path,sha in (
        (dts,'0d43f123c5a81bd45ce327512caea994635daa6cc6bea59f0e534d1ba57b412b'),
        (dma,'863abd74109cc4b6a05f016b41c6b1fee736209385703d33ae38f7bf8b920c26'),
        (rpc,'e0f182aa23286f3ca5d7c9fe5ea7e0595f00a0693ea7ec1b149ab3843d4fdbfe'),
        (hal,'4a1bb2255484ff5bc63a9ba0826885c44a6bc65b192b45c134a0ea3775bf5b4a'),
        (abi,'69ccf6971575a6b8872f1c60fd2e0904e9ff66471636a60ed6f96dd5a1a95dee')):
        assert digest(path)==sha, path
    source = dts.read_text()
    def node(marker):
        at = source.index(marker)
        end = source.index('};',at)
        return source[at:end]
    pool = node('adsp_mem_heap: adsp_heap_region {')
    assert all(s in pool for s in ('shared-dma-pool','reusable;', '0x400000>', '0xc00000>', 'phandle = <0x59>'))
    assert 'reg = ' not in pool and '0xffffffff>' in pool
    smmu = node('apps_smmu: apps-smmu@15000000 {')
    assert 'phandle = <0x23>' in smmu and '0x15000000 0x00 0x100000>' in smmu
    fast = source.split('qcom,glink-channels = "fastrpcglink-apps-dsp";',1)
    assert 'memory-region = <0x59>;' in fast[0][-256:] and 'qcom,vmids = <0x16 0x25>' in fast[0][-256:]
    cb = fast[1].split('compute-cb@2 {',1)[1].split('};',1)[0]
    pcm = node('msm_audio_ion: qcom,msm-audio-ion {')
    assert 'iommu-addresses = <0x61d 0x00 0x00 0x00 0x18000000>' in pcm
    assert 'pd-type = <0x02>' in cb and 'reg = <0x04>' in cb
    def matches(s,header):
        cells = [int(n,16) for n in re.search(r'iommus = <([^>]+)>;',s)[1].split()]
        assert len(cells)==6 and cells[0]==cells[3]==0x23
        fields = [(cells[i],cells[i+1]) for i in (1,4)]
        for sid,mask in fields: assert f'0x{mask<<16 | sid:08x}' in header
        return fields
    f,p = matches(cb,rpc.read_text()),matches(pcm,dma.read_text())
    # ARM stream matching masks mark ignored bits. Check every pair across contexts.
    assert all((a^b)&~(m|n)&0x7fff for a,m in p for b,n in f)
    assert 'kIova = 0x18000000' in dma.read_text() and '0xffd00000' in rpc.read_text()
    assert 'layout.bytes + 3 * kPage' in dma.read_text()
    assert 'kReplyOffset = 0x83000, kReplyBytes = 0x40000' in rpc.read_text()
    assert 'kAudioServerPlugInIOOperationWriteMix' in hal.read_text()
    assert 'kAudioServerPlugInIOOperationReadInput' not in hal.read_text()
    assert not any('Ace6tAudio'+s in abi.read_text() for s in ('InputMemory','StartInput','StopInput'))
    def layout(iova,size,fields):
        assert iova%4096 == size%4096 == 0 and iova+size<=2**32
        return dict(iova=[hex(iova),hex(iova+size)],data_bytes=size,table_bytes=3*4096,
                    contiguous_bytes=size+3*4096,sid_mask=[[hex(i),hex(m)] for i,m in fields])
    return dict(dts_sha256=digest(dts),stock_pool_bytes=0xc00000,pool_alignment=0x400000,
                heap_descriptor_bytes=3<<20,stock_pool_fixed_pa=False,
                pcm=layout(0x18000000,3*4096,p),fastrpc=layout(0xffd00000,0x83000+0x40000,f),
                pinned_hal_read_input=False,pinned_abi_input=False)


def receipt(state, live=False):
    # The build directory may have been rebuilt since an archival capture.
    # Compare the actual EFI payload for each archive, not a newer COFF object.
    obj = 'work/full74/fw/obj/DarwinBoot-PLR.obj'
    if live: assert digest(ROOT/obj)==state['inputs'][obj]
    for name in ('work/full74/fw/DarwinBoot-PLR.c',
                 'port-full74/device/patches/plr-darwin-audio.patch'):
        assert digest(ROOT/name)==state['inputs'][name],name
    boot = (WORK/'fw/DarwinBoot-PLR.c').read_text()
    assert all(x in boot for x in ('AllocateMaxAddress, EfiReservedMemoryType',
        'AudioHeapBytes = 3 * SIZE_1MB','Candidate < 0xbbd40000ULL',
        'Candidate > 0xc2240000ULL - AudioHeapBytes','plrRadioScan(&radioMap,1,Map,MapSize',
        'FreePages (AudioHeapAddress, EFI_SIZE_TO_PAGES (3 * SIZE_1MB))'))
    assert 'AudioHeapAddress' not in boot[boot.index('plrRadioScan(&radioMap,0'):boot.index('Status = gBS->ExitBootServices')]
    spans = plrloader.WINDOWS
    assert len(spans)==8 and all(a+n<=bounds[0] or a>=bounds[1] for a,n in spans)
    return dict(loader_sha256=state['driver']['sha256'],driver_bytes=state['driver']['bytes'],
                object_sha256_recorded=state['inputs'][obj],object_rechecked=live,
                reserved_type_requested=True,heap_candidate=[hex(x) for x in bounds],
                radio_spans=len(spans),radio_map_covers_audio=False)


def routes(blob):
    names = plistlib.loads(blob)['Configurations']
    assert len(names)==9 and all(k.startswith('speaker_') for k in names)
    return dict(aid0_speaker_routes=len(names),aid0_mic_routes=0)


def capture(folder,boot):
    meta = read(folder/'xnu-usb.json')
    sub = read(folder/'submitted.json')
    log = folder/'xnu.log'
    assert meta['boot_id']==sub['requested_nonce']==boot['nonce']
    assert sub['image']==boot['image_sha256'] and sub['kernel']==boot['kernel']
    assert meta['bytes']==log.stat().st_size and meta['sha256']==digest(log)
    with log.open('rb') as f:
        prefix = f.read(2**20).split(b'\n')[:-1]
    def records(kind):
        return [{k.decode():int(v) for k,v in re.findall(rb'(\w+)=(-?\d+)',line)}
                for line in prefix if line.startswith(b'PLR '+kind+b' v1 ')]
    final = [d for d in records(b'audio') if d.get('phase')==2]
    assert not any(r[k] for r in final for k in ('assign','audio_dma','play'))
    out = dict(capture_sha256=meta['sha256'],sample_scope='first MiB',terminal=final,
               apm=records(b'apm'),radio_map=records(b'rmap'))
    if boot['nonce']=='27dd9857c1e9f76d':
        assert len(final)==1 and (final[0]['heap'],final[0]['rpc'],final[0]['rc'])==(7,5,45)
        assert out['apm'][0]['dxewin']==1 and out['apm'][0]['tx40']==0
        assert out['radio_map']==[dict(valid=1,raw=99,final=99)]
        assert b'DARWINBOOT: Audio PD heap pa=' not in (folder/'firmware.log').read_bytes()
    return out


def archive(folder):
    boot = read(folder/'boot.json')
    assert (boot['nonce'],boot['machine'],boot['donor'],boot['build'])==(folder.name,'PLR110','D74AP','22G100')
    data = payload(folder,boot)  # SHA-256 of image, FAT, KC, ADT and addon
    report = folder/'source/plr-loader.json'
    state = read(report)
    with (folder/'boot.img').open('rb') as f:
        f.seek(4096+0x400000)
        fd = f.read(0x300000)
    volume, = fv.volumes(fd,1)
    driver, = [parts[0x10] for guid,name,parts in fv.files(volume) if guid==plrloader.GUID and name=='DarwinBoot']
    loader = plrloader.verify_driver(driver,True)
    assert state['driver']==loader and loader['sha256']==boot['darwinboot']
    actual = plrloader.verify_firmware(fd,fv,driver)
    assert actual['fd_sha256']==boot['firmware']
    assert boot['loader_checks']==dict(actual,receipt_sha256=digest(report),inputs=len(state['inputs']),diagnostic=True)
    k = data['kernel.macho']
    assert b'assign=0 audio_dma=0 play=0' in k
    new = b'PLR aroute v1' in k
    assert new==(b'PLR acredit v1' in k)
    if new:
        for name in ('PlrAudioRoute.hpp','PlrAudioPcm.hpp'):
            assert digest(folder/'source/device/package'/name)==digest(DEVICE/'package'/name)
    files = entries(data['kernel.macho.gpuaddon'])
    for key,(n,h) in TABLE.items():
        b = files['fw/adsp/plr110-'+key+'.bin']
        assert len(b)==n and hashlib.sha256(b).hexdigest()==h
    assert not any('mic-' in name for name in files if name.startswith('fw/adsp/'))
    for tag,n in [('rx',240612),('tx',13484)]:
        assert len(files['fw/adsp/libtfadsp_sb5_5_'+tag+'.so'])==n
    return dict(nonce=folder.name,image_sha256=boot['image_sha256'],kernel_sha256=boot['kernel'],
                adt_zero_placeholder=adt(data['kernel.macho.adt']),**receipt(state),**routes(files[vad]),
                in_memory_graph_check=new,acdb_files=len(TABLE),adsp_files=sum(k.startswith('fw/adsp/') for k in files),
                hal_sha256=hashlib.sha256(files['audio/Ace6tAudio.driver/Ace6tAudio']).hexdigest(),
                evidence=capture(folder,boot) if (folder/'xnu.log').is_file() else None)


def build():
    path = ROOT/'port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree/build/plr-touch'
    ledger = read(path/'build.json')
    p = ledger['checks']['peripherals']
    for name in ('PlrAudioPcm.hpp','PlrAudioRoute.hpp','Ace6tAdsp.cpp','Ace6tAudioService.cpp'):
        assert p['adapted'][name]==digest(path/'plr-peripherals'/name)
        if name.endswith('.hpp'): assert p['adapted'][name]==digest(DEVICE/'package'/name)
    assert p['sources']['plr_audio.py']==digest(DEVICE/'scripts/plr_audio.py')
    objects = {name:digest(path/name) for name in ('Ace6tAdsp.o','Ace6tAudioService.late.o')}
    assert all(ledger['objects'][k]==v for k,v in objects.items())
    assert digest(path/'libPlrTouch.a')==ledger['archive']
    worker = (path/'plr-peripherals/Ace6tAdsp.cpp').read_text()
    assert worker.count('qcom_glink_send(')==1 and 'gpr_spf_next(&apm, packet)' in worker
    assert not any(x in worker for x in ('dma.open(', 'assign(true)', 'ace6t_audio_publish', 'rpc.start()'))
    assert all(s in (path/'Ace6tAdsp.o').read_bytes() for s in (b'PLR aroute v1',b'PLR acredit v1'))
    state = read(plrloader.RECEIPT)
    assert plrloader.verify_driver(plrloader.DRIVER.read_bytes(),True)==state['driver']
    return dict(scope='local object and staging only',**receipt(state,live=True),objects=objects,
                **routes((WORK/'addon-stage'/vad).read_bytes()))


if __name__=='__main__':
    cli=argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--archive',type=Path,action='append',default=[])
    cli.add_argument('--build',action='store_true')
    cli.add_argument('--require-ready',action='store_true',help='fail closed until hardware evidence exists')
    args=cli.parse_args()
    out=dict(layout=fixed(),archives=[archive(f.resolve()) for f in args.archive],
             current_build=build() if args.build else None,
             exclusive_heap='unverified',dma_owner='unverified',capture_dma='not implemented',
             playback_ready=False,recording_ready=False)
    print(json.dumps(out,indent=2,sort_keys=True))
    if args.require_ready: raise SystemExit(2)
