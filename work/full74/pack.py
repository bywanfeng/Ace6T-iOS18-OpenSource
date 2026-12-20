"""Fastboot boot v4, direct SEC + Mu DXE + raw UniXNU FAT + C.11 fallback."""
from pathlib import Path
import os,json
os.umask(0o077)
if not __debug__:raise RuntimeError('Enable assertions')
D=Path(__file__).resolve().parent
I=D.parent/'mu-high74/inputs'
M=D/'uefi/mu'
B=M/'Build/macanPkg/DEBUG_CLANGPDB'
O=D/'out'
def read(p):return json.loads(p.read_text())
import zlib,sys,secrets,tempfile,hashlib,subprocess as sp,struct,uuid,re
sys.path.insert(0,str(I))
from unixnu import bootimg
NDK=Path(os.environ.get('PLR_CLANG_BIN', str(Path.home()/'Library/Android/sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/darwin-x86_64/bin')))
os.environ.update(TMPDIR=str(D/'tmp'),PYTHONDONTWRITEBYTECODE='1',PATH=str(NDK)+os.pathsep+os.environ['PATH'])
def digest(data):return hashlib.sha256(data).hexdigest()
def pack():
    fat=(D/'plr110-fat.img').read_bytes()
    extent=read(D/'kernel-extent.json')
    payload=read(D/'payload.json')
    kc=read(D.parents[1]/'port-full74/collection.json')
    assert digest(fat)==extent['volume_sha256']==payload['sha256'] and len(fat)==0x8000000
    assert fat[71:82]==b'UNIXNU     ' and fat[82:90]==b'FAT32   '
    assert kc['sha256']==extent['kernel_sha256'] and kc['mapping_complete'] and not kc['missing'] and not kc['stubbed']
    assert payload['files']['EFI/UniXNU/Payloads/kernel.macho.adt']==read(D.parents[1]/'port-full74/loader.json')['adt']
    fv=(B/'FV/FVMAIN.Fv').read_bytes()
    import c11
    entries={g:p for g,n,p in c11.a.files(fv)}
    manifest=read(D/'c11-provenance.json')
    for name,expected in manifest['drivers'].items():
        guid,_,parts=c11.entry(name)
        assert expected['sha256']==digest(parts[16])
        expected_pe=parts[16]
        if name=='UsbfnDwc3Dxe':
            import usb_debug
            expected_pe,metadata=usb_debug.build(expected_pe)
            assert metadata==expected['io_trace']
        elif name=='UsbConfigDxe':
            expected_pe=c11.usb0_detach(expected_pe)
            assert digest(expected_pe)==expected['usb0_detach']['sha256']
        assert entries[guid][16]==expected_pe
    order=entries[c11.a.ORDER][25]
    indices=[order.index(uuid.UUID(c11.entry(n)[0]).bytes_le) for n in
             ('ShmBridgeDxeLA','ScmDxeCompat','MailboxDxe','QcomScmiDxe','ClockDxe','UsbfnDwc3Dxe')]
    assert all(x%16==0 for x in indices) and indices==sorted(indices)
    board_tree=(D.parents[1]/'packages/ColorOS-C11-stock/xbl_config.img').read_bytes()[0xf604:0xf604+196112]
    assert digest(board_tree)=='93aca32be24cd65b829fc5a5f703112e09202efca4fbe7d310bbf197706ad890' and fv.count(board_tree)==1
    driver=(D/'link/out/DarwinBoot.fw.efi').read_bytes()
    assert fv.count(driver)==1 and bytes.fromhex(kc['sha256']) in fv
    assert uuid.UUID('68a710ab-a58d-4c0b-be1e-5f6ee2c36ad8').bytes_le not in fv
    assert uuid.UUID('bc9b4091-6f29-48b6-bf34-3edd208fa00a').bytes_le not in fv
    assert uuid.UUID('e2534a24-1d9a-4a54-aaec-be8836d0f45d').bytes_le not in fv
    assert uuid.UUID('ea888df7-d431-44af-844c-7b29390f2758').bytes_le not in fv
    assert uuid.UUID('3806cdf0-c281-4345-9b1e-49dfb3126923').bytes_le not in fv
    pe=struct.unpack_from('<I',driver,0x3c)[0]
    assert driver[pe:pe+4]==b'PE\0\0' and struct.unpack_from('<Q',driver,pe+48)[0]==0
    assert all(struct.unpack_from('<II',driver,pe+24+112+5*8))  # keep PE32+ relocations
    report=(D/'logs/build-report.txt').read_text()
    assert re.search('PcdEmuVariableNvModeEnable.*= 1',report)
    modules=[Path(l.split('=',1)[1].strip()).parent.name for l in (B/'FV/FVMAIN.inf').read_text().splitlines() if l.startswith('EFI_FILE_NAME')]
    assert modules and not any(re.search('Ufs|NvmExpress|PartitionDxe|SdMmc|MassStorage|RawLog|BdsDxe|OplusProject|OcdtDxe|FvUtilsDxe',m,re.I) for m in modules),modules
    assert 'ArmPsciResetSystemLib.inf' in report
    stock=(I/'boot_a.img').read_bytes()
    size,rd=struct.unpack_from('<II',stock,8)
    kernel=stock[4096:4096+size]
    offset,res,flags=struct.unpack_from('<QQQ',kernel,8)
    assert not offset and not rd and kernel[56:60]==b'ARMd' and size<=res<0x4000000
    fd=(B/'FV/SILICIUM_UEFI.fd').read_bytes()
    assert len(fd)==0x300000 and struct.unpack_from('<I',fd)[0]==0x14000400
    import plrloader
    loader_state=plrloader.check(payload)
    # A loader with a real AudioPdHeap must never be paired with the
    # previous attach/SCM owner merely because its FAT is still available.
    kernel_check=(D.parents[1]/kc['file']).read_bytes()
    assert digest(kernel_check)==kc['sha256']==payload['files']['EFI/UniXNU/Payloads/kernel.macho']
    assert b'PLR audio v1 phase=' in kernel_check and b'assign=0 audio_dma=0 play=0' in kernel_check
    assert b'PLR audio HAL maps=' not in kernel_check
    if loader_state['driver']['local_diag']:
        assert {'plr-ui-lag=1','plr-spi4=1'}<=set(payload['kernel_args'])
        assert b'PLR rmap v1 valid=' in kernel_check and b'PLR rspan v1 id=' in kernel_check
    del kernel_check
    loader_meta=plrloader.verify_firmware(fd,c11.a,driver,fv)
    loader_receipt=plrloader.encode(loader_state)
    loader_meta.update(receipt_sha256=digest(loader_receipt),inputs=len(loader_state['inputs']),
                       diagnostic=loader_state['driver']['local_diag'])
    nonce=secrets.token_hex(8)
    with tempfile.TemporaryDirectory(dir=D/'tmp') as temp:
        t=Path(temp)
        def run(*args):sp.run(args,cwd=t,check=True)
        f=I/'libfdt'
        (t/'marker.h').write_text('#define BUILD_NONCE 0x'+nonce+'ULL\n')
        layout=dict(FAT_BYTES=len(fat),FAT_CRC=zlib.crc32(fat),STOCK_BYTES=size,STOCK_CRC=zlib.crc32(kernel))
        assert size%8==0 and len(kernel)==size
        (t/'Layout.h').write_text(''.join('#define '+k+' '+hex(v)+'ULL\n' for k,v in layout.items()))
        # Reuse the SEC scanner before any low FD/heap write, adapting only
        # the freestanding integer types and libfdt include path.
        base=I/'mu/Mu_Basecore/MdePkg/Library/BaseFdtLib'
        types='#include <stdint.h>\n#include <stddef.h>\ntypedef uint64_t UINT64;\ntypedef size_t UINTN;\n#define MAX_UINT64 UINT64_MAX'
        (t/'PlrFdt.h').write_text((base/'PlrFdt.h').read_text().replace('#include <Base.h>',types))
        (t/'PlrFdt.c').write_text((base/'PlrFdt.c').read_text().replace('libfdt/libfdt/libfdt.h','libfdt.h'))
        src=[D/'entry.S',D/'prelude.c',I/'minic.c',t/'PlrFdt.c']+[f/(x+'.c') for x in ('fdt','fdt_ro','fdt_rw','fdt_check','fdt_wip')]
        run(NDK/'clang','--target=aarch64-linux-android35','-ffreestanding','-fno-builtin','-mstrict-align',
            '-mgeneral-regs-only','-march=armv8-a+crc','-nostdlib','-O2','-fpie','-ffunction-sections','-fdata-sections',
            '-fno-stack-protector','-fno-unwind-tables','-fno-asynchronous-unwind-tables','-I',f,'-I',t,
            '-DKERNEL_FLAGS='+hex(flags),'-DKERNEL_RESERVE='+hex(res),'-c',*src)
        run(NDK/'ld.lld','-T',I/'pass-image.lds','--gc-sections','--no-undefined','-o','prelude.elf',*[p.stem+'.o' for p in src])
        run(NDK/'llvm-objcopy','-O','binary','prelude.elf','prelude.bin')
        pre=(t/'prelude.bin').read_bytes()
        assert len(pre)<0x80000
        meta=struct.pack('<4Q',0x504c524641543031,len(fat),int(nonce,16),layout['FAT_CRC'])
        image=pre.ljust(0x400000,b'\0')+fd+meta.ljust(0x100000,b'\0')+fat+kernel
        assert image[0x800000:0x8800000]==fat and len(image)==0x8800000+size
        assert struct.unpack_from('<QQQ',image,8)==(0,0x8800000+res,flags)
        (t/'Image').write_bytes(image)
        (t/'empty').write_bytes(b'')
        run(sys.executable,M/'Resources/Scripts/mkbootimg.py','--header_version','4','--kernel',t/'Image','--ramdisk',t/'empty','-o',t/'boot.img')
        data=(t/'boot.img').read_bytes()
        info=bootimg.verify(t/'boot.img',image,b'',t/'empty',dict(header_version=4,pagesize=4096),'none')
        assert len(data)<805306368 and data[4096+0x8800000:4096+len(image)]==kernel
        reference=read(D/'conf/anchors/mu-pass-56af9709f4047f63.json')
        assert digest(stock)==reference['before_hashes']['boot_a']
        info.update(nonce=nonce,machine='PLR110',donor='D74AP',build='22G100',ios='18.6.2',
                    image_sha256=digest(data),image_bytes=len(data),stock_partition_sha256=digest(stock),
                    stock_offset=0x8800000,marker='/sys/firmware/devicetree/base/chosen/unixnu,plr110-full74',
                    firmware=digest(fd),board_dt=digest(board_tree),darwinboot=digest(driver),payload=payload,kernel=kc['sha256'],
                    firmware_modules=modules,transfer='PLR18USB',volume_bytes=8659980407,
                    loader_checks=loader_meta,diagnostic_return=False,ios_booted=False)
        dest=O/nonce
        dest.mkdir()
        for n in ['boot.img','prelude.elf','prelude.bin','Layout.h']:(t/n).replace(dest/n)
        (dest/'boot.json').write_text(json.dumps(info,indent=2)+'\n')
        (dest/'c11-provenance.json').write_text(json.dumps(manifest,indent=2)+'\n')
        import shutil
        (dest/'source').mkdir()
        (dest/'source/plr-loader.json').write_bytes(loader_receipt)
        # Archive the locator with the image. A later build rewrites the live
        # FAT and its extent while a previous boot may still be on screen.
        (dest/'source/kernel-extent.json').write_text(json.dumps(extent,indent=2)+'\n')
        port=D.parents[1]/'port-full74'
        shutil.copytree(port/'device',dest/'source/device',ignore=shutil.ignore_patterns('__pycache__','*.pyc'))
        if 'plr-spi4=1' in payload['kernel_args']:
            shutil.copytree(D.parent/'hid-path/src',dest/'source/hid-path')
        state=read(port/'inputs.json')['driver:AppleKeyStoreState']
        upstream=port.parent/state['path']
        archive=dest/'source/AppleKeyStoreState'
        archive.mkdir()
        for name in ('LICENSE','README.md','NativeKeyStoreEvents.cpp'):
            shutil.copy2(upstream/name,archive/name)
        (archive/'revision.txt').write_text(state['commit']+'\n')
        # Record the software-key-only source separately from the ABI header.
        aes=dest/'source/SoftwareAES'
        aes.mkdir()
        tree=Path(read(port/'resolved.json')['output'])/'tree'
        built=tree/'build/sheng-platform-power'
        aes_info=read(built/'build.json')['checks']['aes']
        for file,field in [('NativeAES.cpp','source'),('OriginalAESABI.h','header')]:
            assert digest((built/file).read_bytes())==aes_info[field]
            shutil.copy2(built/file,aes/file)
        shutil.copy2(tree/'drivers/SoftwareAES/LICENSE',aes/'LICENSE')
        nuwa=D.parent/'ios18/nuwa-locked'
        assert digest((nuwa/'package/SoftwareAesProbe.cpp').read_bytes())==aes_info['probe']
        shutil.copy2(nuwa/'package/SoftwareAesProbe.cpp',aes/'SoftwareAesProbe.cpp')
        shutil.copy2(nuwa/'LICENSE',aes/'Nuwa.LICENSE')
        (aes/'binding.json').write_text(json.dumps(aes_info,indent=2)+'\n')
        # Archive the compiled SMP overlay and GPU source, keeping firmware
        # private to the local device tree and the temporary boot payload.
        shutil.copytree(tree/'drivers/ArmCpu',dest/'source/ArmCpu',ignore=shutil.ignore_patterns('.git'))
        gpu=read(tree/'build/plr-touch/build.json')['checks']['gpu']
        gpu_dir=dest/'source/A829'
        gpu_dir.mkdir()
        for name,hashval in gpu['source'].items():
            file=tree/'build/plr-touch/plr-a829'/name
            assert digest(file.read_bytes())==hashval
            shutil.copy2(file,gpu_dir/name)
        (gpu_dir/'manifest.json').write_text(json.dumps(gpu,indent=2)+'\n')
        for item in ('build.py','inputs.json'):
            shutil.copy2(port/item,dest/'source'/('port-'+item))
        # The IOService stays offline for Metal. A829 is a private 2D backend.
        offline=dest/'source/NativeOfflineAccelerator'
        offline.mkdir()
        accel_info=read(tree/'build/plr-touch/build.json')['checks']['accel']
        repo=D.parent/'ios18/AdrenoMetal-bfb49d4'
        for file,field in [('NativeOfflineAccelerator.cpp','source'),('OriginalAcceleratorABI.h','header')]:
            assert digest((repo/file).read_bytes())==accel_info[field]
            shutil.copy2(repo/file,offline/file)
        shutil.copy2(repo/'LICENSE',offline/'LICENSE')
        (offline/'binding.json').write_text(json.dumps(accel_info,indent=2)+'\n')
        vol=dest/'source/volatile'
        vol.mkdir()
        for name in ('PlrVolatileCore.hpp','PlrVolatileInput.hpp','PlrVolatileData.cpp'):
            shutil.copy2(D.parent/'island/driver'/name,vol/name)
        for name in ('PlrLease.hpp','Group.cpp'):
            shutil.copy2(port.parent/'src/volumes'/name,vol/name)
        for file in ('collection.json','verify.py','verify-collection.py','hid-data.patch','layout.json'):
            shutil.copy2(port/file,dest/'source'/file)
        clock=dest/'source/evidence/watchdog-081645'
        clock.mkdir(parents=True)
        for name in ('provider.py','provider.json'):
            shutil.copy2(D/'evidence/watchdog-081645'/name,clock/name)
        # Store the exact upstream inputs with each console-enabled candidate.
        if (port/'device/scripts/plr_usblog.py').exists():
            log_sources=dest/'source/evidence/community-log'
            log_sources.mkdir(parents=True)
            shutil.copy2(D/'evidence/community-log/qcom-usb.tgz',log_sources/'qcom-usb.tgz')
        for file in D.iterdir():
            if file.is_file() and file.suffix in ('.py','.h','.S','.c','.inf','.sh','.command'):
                shutil.copy2(file,dest/'source'/file.name)
        # The device protocol, collector and readers must remain reviewable
        # together even if the development tree moves on during a capture.
        if payload['gpuaddon_checks'].get('data_space_v1'):
            readers=dest/'source/tools'
            readers.mkdir()
            for file in ('check-plr-ui.py','check-plr-swipe.py','check-plr-session.py',
                         'check-plr-run.py','check-plr-lag.py','check-plr-prefix.py','watch-ios-log.py'):
                shutil.copy2(port.parent/'tools'/file,readers/file)
        # Recovery reads out/pending for the previous submitted boot.
        # Offline builds during that window must not change its identity.
        if 'plr-spi4=1' in payload['kernel_args']:
            assert os.environ.get('PLR_TOUCH_IMAGE')=='1' and os.environ.get('PLR_STAGE_ONLY')=='1'
            target='touch-staged'
        else:
            target='staged' if os.environ.get('PLR_STAGE_ONLY')=='1' else 'pending'
        tmp=O/(target+'.tmp')
        tmp.write_text(nonce+'\n')
        tmp.replace(O/target)
        print(dest,len(data),info['image_sha256'])
if __name__=='__main__':pack()
