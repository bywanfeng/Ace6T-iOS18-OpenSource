"""Resolve upstream schema 2 offline and check only the diagnostic stage."""
from pathlib import Path
from types import SimpleNamespace as NS
import sys,os,json,subprocess
root=Path(__file__).resolve().parents[1]
os.chdir(root)
sys.path.insert(0,str(root/'work/ios18/ci/scripts'))
from unixnu import profiles,config
def load():
 device=root/'src/plr110'
 raw=config.load_toml(device/'board.toml')
 ctx=NS(root=root/'src/profile',device=device,raw_board=raw,board=raw,args=NS(local_module=[],local=None),schema_version=2,profile_roots={'device':device})
 ctx.board=b=profiles.load(ctx,allow_fetch=False)
 assert b['board']['example'] and b['os']['xnu_version']=='11417.140.69'
 assert b['ipsw']['build']=='22G100' and b['ipsw']['device_class']=='d64ap' and b['arch']['name']=='arm64e' and b['arch']['page_size']==4096
 assert b['soc']['name']=='SM8845' and b['payload']['kernel_args']==['-v']
 assert b['components']['include']==['ArmDTPlatform','ArmCpu','RamBlock','VerifiedRoot','GopFramebuffer','XnuPrelink']
 assert not b['kernel']['archives'] and all(s not in b for s in ['bootimg','firmware','package'])
 parts=b['kernel']['config_fragments']
 cfg={}
 for f in [profiles.resolve_path(ctx,k) for k in parts]+[device/'configs'/b['kernel']['defconfig']]:
  cfg.update(config.parse_config(f.read_text()))
 assert not any(v in (True,'y',1,'1') for k,v in cfg.items() if 'UFS' in k or 'PANIC_REGION' in k)
 ctx.config=cfg
 return ctx
if __name__=='__main__':
 ctx=load();t=ctx.board['device_tree'];output=Path('builds/plr110-ios18-host.dtb')
 tool=Path('work/dtc-1.8.1/dtc')
 subprocess.run([tool,'-i',profiles.resolve_path(ctx,t['include_dirs'][0]),'-I','dts','-O','dtb','-o',output,profiles.resolve_path(ctx,t['source'])],check=True)
 assert b'ufs' not in output.read_bytes().lower()
 Path('reports/profile.json').write_text(json.dumps({'scope':'host-only, not bootable','board':ctx.board,'config':ctx.config},indent=2)+'\n')
 print(ctx.board['os']['name'],ctx.board['soc']['name'],output,output.stat().st_size)
