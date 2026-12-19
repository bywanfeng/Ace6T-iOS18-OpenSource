"""Assemble the PLR110 Gen8.9 backend from the pinned v65 board, in isolation."""
from plr_build import *
import shutil

def section(src,start,end,body=''):
    i=src.index(start)
    return src[:i]+body+src[src.index(end,i):]

def fit_gmu_image(src,firmware_sha):
    # PLR110's collected Gen8.9 image requests 0x2cb60 bytes at 0x300000.
    # Keep the warmboot page after the aligned range. HFI uses regions[14].iova.
    assert firmware_sha=='259c6a9f3b59333da4d99a966dc313853b571989b35022464ceb38e9aaef4e8c'
    for original,updated in (
        ('{0x00300000, 0x2a000, true,','{0x00300000, 0x2d000, true,'),
        ('{0x0032a000, 0x01000, false,','{0x0032d000, 0x01000, false,'),
        (r'GMU init=%08x reset=%08x\n", result, reg(0x1f800)',
         r'GMU init=%08x reset=%08x fsr=%08x\n", result, reg(0x1f800), fsr')):
        assert src.count(original)==1
        src=src.replace(original,updated)
    return src

def build_gpu(a):
    boards=project/'work/board/pinned'
    b=boards/'UniXNU-ace6t'
    rev='f40f949963b5e7e9f4622ce301a36cda573add6f'
    assert output('git','-C',b,'rev-parse','HEAD')==rev
    assert not output('git','-C',b,'status','--porcelain','--untracked-files=no')
    dest=a.out/'plr-a829'
    dest.mkdir(exist_ok=True)
    package=b/'package'
    smmu=boards/'ArmSmmu4K'
    # Keep the SPI transport on its exact original interfaces. GPU TUs see
    # the patched page-table builder first via quoted includes in this dir.
    for leaf in ('ArmSmmu4K.c','ArmSmmu4K.h'):
        shutil.copyfile(smmu/leaf,dest/leaf)
    delta=package/'gpu-patches/ArmSmmu4K.patch'
    (dest/'ArmSmmu4KAliases.h').unlink(missing_ok=True)
    sp.run(['git','apply','--include=ArmSmmu4K.c','--include=ArmSmmu4K.h','--include=ArmSmmu4KAliases.h',str(delta)],cwd=dest,env={**os.environ,'GIT_CEILING_DIRECTORIES':str(dest.parent)},check=True)
    for leaf in ['Sm8750Scm.c','Sm8750Scm.h','Ace6tA829GmuDdr.cpp','Ace6tA829GpuSurvey.cpp',
                 *(x.name for x in package.glob('Ace6tA829*.h'))]:
        shutil.copyfile(package/leaf,dest/leaf)
    shutil.copyfile(smmu/'LICENSE',dest/'Smmu.LICENSE')
    (dest/'Board.SOURCE').write_text('https://github.com/zhangxucheng018/UniXNU-ace6t/tree/'+rev+
        '/package\nSPDX-License-Identifier: BSD-2-Clause-Patent\n')
    # The donor publishes a private minidump region below its ADT. Our RAM
    # boot has no such reservation. Keep the board breadcrumbs in owned BSS.
    survey=dest/'Ace6tA829GpuSurvey.cpp'
    s=section(survey.read_text(),'extern "C" int native_owner_data_stage;', 'extern "C" void ace6t_a829_gpu_survey(void) {',
              'alignas(64) static volatile uint32_t plrTrace[1024];\n')
    s=section(s,'    if (runtime && !runtime_start_ready)', '    unsigned enabled = runtime;')
    s=section(s,'    volatile uint32_t *trace = reinterpret_cast', '    ace6t_gpu_trace_pair(trace, 1848,',
              '    volatile uint32_t *trace = plrTrace;\n')
    survey.write_text(s.replace('"ace6t-gpu-client"','"plr-a829"'))
    ddr=dest/'Ace6tA829GmuDdr.cpp'
    s=section(ddr.read_text(),'void publishGpuDump(', 'void cpSnapshot(')
    s=s.replace('    publishGpuDump(record);\n','')
    s=section(s,'extern volatile int native_gpu_addon_stage', 'volatile uint32_t ace6t_a829_bootstrap_marker')
    s=section(s,'            cpDiagnostic(record,72,native_gpu_addon_stage);','            if (!runtimeLost) {')
    s=section(s,'    extern volatile uint32_t ace6t_touch_poll_count,','    memcpy(profile + 8,','    profile[4] = uint32_t(pages);\n')
    s=section(s,'                // The initialization vote','                const auto &level',
              '                // 2D scaling only, stock 500 MHz OPP on this board.\n                constexpr unsigned desktopIndex = 13;\n')
    s=s.replace('"ace6t-gpu-client"','"plr-a829"')
    assert not any(x in s for x in ('native_gpu_addon','0x81cf3000','ace6t_touch_poll_count'))
    assert '0x9959a000' in s and 'Sm8750ScmPasAuthAndReset' in s
    firmware=project/'device/gpu'
    files={p.name:sha(p) for p in firmware.glob('gen80900_*')}
    assert len(files)==4
    ddr.write_text(fit_gmu_image(s,files['gen80900_gmu.bin']))
    records=(project/'work/collect.log').read_text().splitlines()
    for name,digest in files.items():
        assert any('gpu/'+name in row and digest in row for row in records)
    layout=(project/'device/live.dts').read_text()
    assert 'gpu_microcode_region@9959a000' in layout and '0x9959a000 0x00 0x2000' in layout
    asm=dest/'Ace6tA829Firmware.S'
    sp.run([sys.executable,b/'scripts/embed-a829-firmware.py','--directory',firmware,'--output',asm],check=True)
    # Place the opaque, non-executable device image in the existing kernel
    # data segment. The original 22G100 constant gap is only 0x104000.
    # The device receives a separate allocation, never a mapping of this area.
    body=asm.read_text()
    assert body.count('.section __DATA_CONST,__const')==1
    asm.write_text(body.replace('.section __DATA_CONST,__const','.section __DATA,__data'))
    obj=a.out/'Ace6tA829Firmware.o' 
    sp.run(['xcrun','clang','-target',TRIPLE,'-mkernel','-isysroot','/','-c',asm,'-o',obj],check=True)
    a.objects.append(obj)
    # Only these translation units need the extended ArmSmmu4K types.
    # Source includes stay beside each other to avoid the iOS27 headers.
    shutil.copyfile(kit/'PlrA829.cpp',dest/'PlrA829.cpp')
    shutil.copyfile(kit/'PlrA829.hpp',dest/'PlrA829.hpp')
    for unit in (dest/'ArmSmmu4K.c',dest/'Sm8750Scm.c',survey,ddr,dest/'PlrA829.cpp'):
        a.compile(unit,['-O2','-I'+str(dest),'-Wno-c99-designator','-Wno-reorder-init-list'])
    return dict(rev=rev,firmware=files,patch=sha(delta),source={i.name:sha(i) for i in dest.iterdir() if i.is_file()})
