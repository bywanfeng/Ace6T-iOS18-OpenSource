"""Resolve the real UniXNU CLI with pinned local components. No device or downloads."""
from pathlib import Path as P
import os,json,subprocess as s,hashlib
root=P(__file__).resolve().parents[1];os.chdir(root)
d=root/'work/unixnu-entry';up=d/'upstream';base=root/'work/ios18/ci'
rev='137740473de6ce9026484f69eb3c5d1703cf77ee'
assert s.check_output(['git','-C',base,'rev-parse','HEAD'],text=True).strip()==rev
for rel in ['unixnu','scripts/unixnu/cli.py','scripts/unixnu/config.py','scripts/unixnu/feeds.py','components.toml']:
 assert (up/rel).read_bytes()==s.check_output(['git','-C',base,'show',rev+':'+rel])
paths={'driver:ArmCpu':'work/xnu-build/source/ArmCpu','driver:ArmDTPlatform':'work/xnu-build/source/ArmDTPlatform','driver:GopFramebuffer':'work/xnu-build/source/GopFramebuffer','driver:RamBlock':'work/ios18/RamBlock-00a6e5d','kit:VerifiedRoot':'work/board/ramroot/VerifiedRoot','kit:XnuPrelink':'work/ios18/XnuPrelink-34c8064'}
args=['-D',str(root/'src/plr110'),'--out',str(d/'out')]
inputs=[]
for key,rel in paths.items():
 kind,name=key.split(':'); folder='drivers' if kind=='driver' else 'kits'; repo=root/rel
 expected=s.check_output(['git','-C',base,'rev-parse',rev+':'+folder+'/'+name],text=True).strip()
 actual=s.check_output(['git','-C',repo,'rev-parse','HEAD'],text=True).strip()
 assert expected==actual and not s.check_output(['git','-C',repo,'status','--porcelain','--untracked-files=no'],text=True)
 args+=['--local-module',key+'='+str(repo)]
 inputs.append(dict(component=key,path=rel,commit=actual))
env={**os.environ,'PYTHONDONTWRITEBYTECODE':'1','GIT_NO_LAZY_FETCH':'1','GIT_ALLOW_PROTOCOL':'file'}
cli=['/usr/bin/sandbox-exec','-p','(version 1)(allow default)(deny network*)','python3',str(up/'unixnu')]
def run(name,command,success=True):
 result=s.run(cli+command+args,env=env,text=True,capture_output=True)
 (d/(name+'.log')).write_text(result.stdout+result.stderr)
 assert (result.returncode==0)==success,(name,result.stderr)
 return result
run('defconfig',['defconfig','plr110_ios18_defconfig'])
r=run('resolved',['status','--json']);status=json.loads(r.stdout)
(d/'resolved.json').write_text(json.dumps(status,indent=2)+'\n')
assert status['configured'] and len(status['patch_order'])==0
for m in status['modules']:
 if m['kind']+':'+m['name'] in paths:assert m['origin']=='local (--local-module)' and P(m['path']).is_dir()
k=run('kernel',['build','kernel'],False)
assert 'EXAMPLE device repository' in k.stderr
result=dict(upstream_commit=rev,components=inputs,cli_configuration=True,cli_resolution=True,kernel_exit=k.returncode,kernel_error=k.stderr.strip(),patch_count=0,bootable=False,source_complete=False)
(d/'result.json').write_text(json.dumps(result,indent=2)+'\n')
print('PASS real CLI configuration and six pinned local component paths. Kernel preparation remains incomplete.')
