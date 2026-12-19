"""Trace selected local inputs. This is deliberately not a safe-to-boot verdict."""
import json,re,hashlib,os,subprocess as sp
from pathlib import Path as P
os.chdir(P(__file__).resolve().parents[1])
if not __debug__:raise SystemExit('do not disable assertions')
def read(p):return json.loads(P(p).read_text())
def sha(p):return hashlib.sha256(P(p).read_bytes()).hexdigest()
fw=P('work/uefi-dev/staging/uefi/mu')
man=read('work/uefi-dev/out/integration.json')
sel=man['headless']
matches=sel['source_matches']
assert len(matches['variable_call'])==4 and len(matches['reset_call'])==2
assert not matches['disk_or_flash_call'] and not matches['display_write_or_detach']
facts=[]
def mark(name,f,i,token):
 s=(fw/f).read_text().splitlines()[i-1].strip()
 assert token in s,(name,f,i,s)
 facts.append(dict(role=name,path=f,line=i,text=s,sha256=sha(fw/f)))
common='Mu_Basecore/MdeModulePkg/'
variable=common+'Universal/Variable/RuntimeDxe/'
mark('platform_setting','Silicon/Silicium/SiliciumPkg/SiliciumPkg.dsc.inc',83,'PcdEmuVariableNvModeEnable|TRUE')
mark('package_default',common+'MdeModulePkg.dec',2069,'PcdEmuVariableNvModeEnable|FALSE')
mark('reserved_pool_default',common+'MdeModulePkg.dec',2074,'PcdEmuVariableNvStoreReserved|0|')
mark('emulation_select',variable+'VariableNonVolatile.c',304,'PcdEmuVariableNvModeEnable')
mark('emulation_mode',variable+'VariableNonVolatile.c',310,'EmuNvMode = TRUE')
mark('alternate_real_backend',variable+'VariableNonVolatile.c',313,'InitRealNonVolatileVariableStore')
mark('pool_source',variable+'VariableNonVolatile.c',62,'PcdEmuVariableNvStoreReserved')
mark('pool_allocate',variable+'VariableNonVolatile.c',63,'AllocateRuntimePool')
mark('copy_only_branch',variable+'Variable.c',226,'CopyMem')
mark('alternate_ftw',variable+'VariableDxe.c',624,'PcdEmuVariableNvModeEnable')
mark('capsule_requests_nv',common+'Universal/CapsuleRuntimeDxe/CapsuleService.c',242,'EFI_VARIABLE_NON_VOLATILE')
for t in ('variable_call','reset_call'):
 for f,i in matches[t]:mark(t,f,i,'->SetVariable' if t=='variable_call' else '->ResetSystem')
for name in ('Variable.c','VariableDxe.c','VariableNonVolatile.c'):
 assert variable+name in sel['sources']
assert all(re.search('Ufs|BlockIoDxe|DiskIoDxe|FatPkg|UsbMass|SimpleFb|RamManagerDxe',f,re.I) is None for f in sel['fv'])
fingerprints={}
for p in ['builds/iokit/plr-source.o','builds/iokit/bcm4k/three-volumes.o','builds/staging/receive.arm64e.o','builds/iokit/bcm4k-compact/three-volumes.o','builds/iokit/bcm4k-compact-release/three-volumes.o','builds/staging/compact/receive.arm64e.o']:
 data=sp.check_output(['nm','-u',p],text=True).splitlines()
 forbidden=[n for n in data if re.search('ufs|nvram|gpt|paniclog|flash|/dev/|fastboot|efi_|mount|blkdev|vn_rdwr|vnode',n,re.I)]
 assert not forbidden
 fingerprints[p]=dict(sha256=sha(p),imports=len(data),matched_blocked_names=forbidden)
p=P('work/uefi-dev/out/DiagnosticBds.ffs')
assert sha(p)==read('work/uefi-dev/out/ffs.json')['sha256']
assert not read('work/xnu-build/build/platform-bind/handoff.json')['ufs_present']
result=dict(scope='Static source paths and relocatable-object imports only. No final FV, firmware, kernel or runtime trace.',
 stage_commit=man['commit'],headless_fv_modules=len(sel['fv']),selected_sources=len(sel['sources']),
 selected_concrete_member_calls={k:len(matches[k]) for k in ('disk_or_flash_call','variable_call','reset_call')},
 facts=facts,objects=fingerprints,diagnostic_ffs_sha256=sha(p),
 conditional_result='Runtime pool only IF the final compiler preserves the platform TRUE override AND reserved address is zero.',
 unverified=['effective AutoGen and PCD values','all firmware and SMMU/DMA state','variable, capsule and watchdog execution',
 'UEFI DDR ownership','actual bootloader behavior','real log retrieval','cold restart and ColorOS data retention'],
 safe_to_boot=False)
P('reports/write-audit.json').write_text(json.dumps(result,indent=2)+'\n')
print('PASS selected source and import checks;',len(facts),'traced sites. Hardware approval: NO.')
