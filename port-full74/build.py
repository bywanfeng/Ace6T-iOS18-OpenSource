"""Run the pinned UniXNU kernel pipeline with local modules and CLT."""
import io,tarfile,hashlib,json,os,secrets,subprocess as sp,sys,tomllib,shutil,tempfile
from pathlib import Path
if sys.argv[1:] not in ([],['--prelink-only'],['--adt-only']):
    raise SystemExit('Usage: build.py [--prelink-only | --adt-only]')
port=Path(__file__).resolve().parent
root=port.parent
base=root/'work/ios18/ci'
sources=root/'work/xnu-build/source'
up=port/'UniXNU'
osid='ios-18.6.2-22G100'
board=port/'device'
out=port/'out'
profile=tomllib.loads((up/'profiles/os'/osid/'profile.toml').read_text())
env={**os.environ,'PLR_PROJECT_ROOT':str(root),'GIT_NO_LAZY_FETCH':'1','GIT_ALLOW_PROTOCOL':'file','PYTHONDONTWRITEBYTECODE':'1','PYTHONUNBUFFERED':'1'}
env['PATH']+=os.pathsep+os.environ.get('PLR_CMAKE_BIN',str(Path.home()/'Library/Android/sdk/cmake/3.31.6/bin'))
def git(repo,*args):
    return sp.check_output(['git','-C',repo,*args],text=True,env=env).strip()
rev='137740473de6ce9026484f69eb3c5d1703cf77ee'
for f in [up/'unixnu',up/'components.toml',*(up/'scripts/unixnu').glob('*.py')]:
    if f.name=='devicetree.py':
        original=sp.check_output(['git','-C',base,'show',rev+':scripts/unixnu/devicetree.py'])
        original_file=base/f.relative_to(up)
        if original_file.read_bytes()!=original: raise SystemExit('Unpinned ADT base')
        patched=sp.check_output(['patch','-s','-o','-','-i',str(port/'arm-io.patch'),str(original_file)])
        if f.read_bytes()!=patched: raise SystemExit('Unexpected ADT exporter delta')
        continue
    if git(base,'rev-parse',rev+':'+str(f.relative_to(up)))!=git(base,'hash-object',str(f)): raise SystemExit('Modified pinned CLI '+str(f))
args=['-D',str(board),'--out',str(out),'-j','8']
manifest={'adt_exporter_patch':hashlib.sha256((port/'arm-io.patch').read_bytes()).hexdigest()}
def prelink_overlay(repo,rev):
    # Match the pinned board CI setup without changing either source checkout.
    nuwa=root/'work/ios18/nuwa-locked'
    nuwa_rev='d82fc195e22df547770e56ae16648db91c1be429'
    dest=port/'XnuPrelink'
    patch='patches/xnuprelink/0001-fileset-allocate-overflowing-segments.patch'
    fixture='work/island/fileset-22G100-d74ap-symbols.json'
    def blob(rel):return sp.check_output(['git','-C',nuwa,'show',nuwa_rev+':'+rel],env=env)
    files={patch:blob(patch),fixture:(root/fixture).read_bytes()}
    assert hashlib.sha256(files[fixture]).hexdigest()=='12d3133b3f9cd32a10eaae3840018919b9de05cf553647a8d4a20baf8e549e37'
    archive=sp.check_output(['git','-C',repo,'archive',rev],env=env)
    dest.mkdir(exist_ok=True)
    with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
        tar.extractall(dest,filter='data')
    apply_env={**env,'GIT_CEILING_DIRECTORIES':str(port)}
    sp.run(['git','apply','-'],cwd=dest,env=apply_env,input=files[patch],check=True)
    local_patch=(port/'hid-data.patch').read_bytes()
    sp.run(['git','apply','-'],cwd=dest,env=apply_env,input=local_patch,check=True)
    manifest['plr_hid_patch']=hashlib.sha256(local_patch).hexdigest()
    delta=(port/'const-pages.patch').read_bytes()
    sp.run(['git','apply','-'],cwd=dest,env=apply_env,input=delta,check=True)
    manifest['const_pages_sha256']=hashlib.sha256(delta).hexdigest()
    (dest/'fixtures'/Path(fixture).name).write_bytes(files[fixture])
    manifest['prelink_overlay']=dict(commit=nuwa_rev,donor='d74ap',local_abi=fixture,sha256={k:hashlib.sha256(v).hexdigest() for k,v in files.items()})
    return dest
def cpu_overlay(repo,rev):
    # The checkout also feeds the single-core recovery build.
    dest=port/'plr-cpu'
    drv=dest/'drivers/ArmCpu'
    drv.mkdir(exist_ok=True,parents=True)
    archive=sp.check_output(['git','-C',repo,'archive',rev],env=env)
    with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
        tar.extractall(drv,filter='data')
    same=root/'work/board/pinned/UniXNU-ace6t'
    pin='f40f949963b5e7e9f4622ce301a36cda573add6f'
    ipi='scripts/patch-armcpu-ipi-setup.py'
    assert git(same,'rev-parse','HEAD')==pin
    assert (same/ipi).read_bytes()==sp.check_output(['git','-C',same,'show',pin+':'+ipi],env=env)
    sp.run([sys.executable,same/ipi,dest],check=True,env=env)
    cpp=drv/'ArmCpu.cpp'
    src=cpp.read_text()
    before='(mpidr & 0xffff) != (affinity & 0xffff)'
    assert src.count(before)==1 and src.count('spiIpiInitialize (dist);')==1
    src=src.replace(before,'(mpidr & 0xffffff) != (affinity & 0xffffff)')
    assert src.count('armcpu_cpu_init_completed = 1;')==1
    src=src.replace('armcpu_cpu_init_completed = 1;', '__atomic_store_n (&armcpu_cpu_init_completed, 1U, __ATOMIC_RELEASE);')
    # 22G100 boots secondaries inside ml_processor_register(). The new CPU
    # can already be running when registration returns. Initialise the
    # IOCPU state beforehand and never overwrite initCPU's later state.
    init='  armcpu_smp_step[logicalId] = 2;\n  setCPUState (kIOCPUStateUninitalized);\n'
    helper='  armcpu_smp_step[self->logicalId] = 3;\n'
    assert src.count(init)==1 and src.count(helper)==1
    src=src.replace(init,'').replace(helper,'')
    offset=src.index('  kern_return_t status = ml_processor_register',src.index('bool ArmCpu::finishSecondary'))
    src=src[:offset]+init+src[offset:]
    # The scheduler waits for all processors in processor_wait_for_start.
    # A step snapshot taken before that wait races the secondary's initCPU.
    epilogue='    ml_cpu_init_completed ();'
    assert src.count(epilogue)==1
    src=src.replace(epilogue, """    for (unsigned i=1; i<ml_get_topology_info ()->num_cpus; ++i) {
      if (armcpu_smp_fail[i] || armcpu_smp_psci_rc[i]) {
        IOLog ("PLR SMP incomplete cpu=%u step=%u psci=%d fail=%u\\n", i,
            armcpu_smp_step[i], armcpu_smp_psci_rc[i], armcpu_smp_fail[i]);
        thread_terminate (current_thread ());
        return;
      }
    }
    ml_cpu_init_completed ();""")
    cpp.write_text(src)
    manifest['plr_smp']=dict(board=pin,ipi=hashlib.sha256((same/ipi).read_bytes()).hexdigest(),
        source=hashlib.sha256(cpp.read_bytes()).hexdigest())
    return drv
def add(key,repo,expected):
    actual=git(repo,'rev-parse','HEAD')
    if actual!=expected or git(repo,'status','--porcelain','--untracked-files=no'): raise SystemExit('Unpinned '+key+' '+actual)
    manifest[key]=dict(path=str(repo.relative_to(root)),commit=actual)
    if key=='kit:XnuPrelink':repo=prelink_overlay(repo,expected)
    if key=='driver:ArmCpu':repo=cpu_overlay(repo,expected)
    args.extend(['--local-module',key+'='+str(repo)])
for name,repo in [('ArmCpu',sources/'ArmCpu'),('ArmDTPlatform',sources/'ArmDTPlatform'),('QcomGeniSpi',sources/'QcomGeniSpi'),('GopFramebuffer',sources/'GopFramebuffer'),('VerifiedRoot',root/'work/board/ramroot/VerifiedRoot'),('XnuPrelink',root/'work/ios18/XnuPrelink-34c8064')]:
    kind='kit' if name in ('VerifiedRoot','XnuPrelink') else 'driver'
    add(kind+':'+name,repo,git(base,'rev-parse',rev+':'+kind+'s/'+name))
add('driver:AppleKeyStoreState',root/'work/ios18/AppleKeyStoreState-309cf58',
    git(base,'rev-parse',rev+':drivers/AppleKeyStoreState'))
add('driver:SoftwareAES',root/'work/ios18/SoftwareAES-e060206',
    git(base,'rev-parse',rev+':drivers/SoftwareAES'))
add('refer:xnu',root/'work/ios18/xnu',profile['os']['xnu_revision'])
for entry in profile['source']:
    name=entry['name']
    add('refer:'+name,root/'work/root-src/IOStorageFamily' if name=='IOStorageFamily' else sources/name,entry['commit'])
    for key,tag in [('ref','TAG'),('commit','COMMIT')]: env['UNIXNU_'+name.upper()+'_'+tag]=entry[key]
add('refer:corecrypto-2023',sources/'corecrypto-2023','11fba65b12d8830630e248dfa8344caf8b065f26')
(port/'inputs.json').write_text(json.dumps(manifest,indent=2)+'\n')
cmd=['/usr/bin/sandbox-exec','-p','(version 1)(allow default)(deny network*)',sys.executable,str(up/'unixnu')]
def run(*stage,**kw):
    print('unixnu',*stage,flush=True)
    rc=sp.run([*cmd,*stage,*args],env=env,cwd=up,**kw).returncode
    if rc: sys.exit(rc)
run('defconfig','plr110_ios18_defconfig')
with (port/'resolved.json').open('w') as f: run('status','--json',stdout=f)
if '--prelink-only' not in sys.argv:
    sp.run([root/'work/dtc-1.8.1/dtc','-I','dts','-O','dtb','-i',port/'soc/dts','-o',port/'plr110.dtb',board/'dts/ace6t.dts'],check=True)
    # A fresh, local platform UUID namespace for CurrentHost preferences. The
    # public ADT value is unrelated to the RAM-only guest's random key material.
    # Extend the checked exporter in a disposable copy. Never create a
    # second memory-map node or expose SM8550 MMIO to the D74 drivers.
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        stage=Path(tmp)
        shutil.copytree(up/'scripts/unixnu',stage/'unixnu',ignore=shutil.ignore_patterns('__pycache__'))
        shutil.copyfile(up/'scripts/make-adt.py',stage/'make-adt.py')
        sp.run(['patch','-p1','--batch','--fuzz=0','-i',str(board/'patches/plr-adt.patch')],cwd=stage,check=True)
        from adt_board import adt_board
        profile_path=adt_board(board/'board.toml',root/'work/full74/private/adt-root.toml',stage)
        sp.run([sys.executable,stage/'make-adt.py','--dtb',port/'plr110.dtb','--os-profile',up/'profiles/os'/osid/'profile.toml','--board',profile_path,'--unique-chip-id',secrets.token_hex(8),'--trust-cache','--gpu-addon','--output',port/'plr110.adt'],env=env,check=True)
if '--adt-only' not in sys.argv:
    run('build','prelink' if '--prelink-only' in sys.argv else 'kernel','--kernelcache',str(root/'packages/d74ap/ipsw/22G100/kernelcache.decompressed'))
