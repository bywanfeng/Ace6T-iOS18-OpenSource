# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Validate compiled source provenance, signed staging and common user/kernel ABI."""
from pathlib import Path
import hashlib,json,re,subprocess as sp
if not __debug__: raise SystemExit('debug assertions required')
root=Path(__file__).resolve().parents[3]
m=root/'work/turnip/build-ios18/mesa-plr110-src'
src=m/'src/freedreno/vulkan/tu_knl_darwin.cc'
g=root/'work/turnip/build-plugin-ios18/src-stage/AdrenoMetal'
f=root/'work/full74/addon-stage/addons/NativeAdrenoMetal.bundle'
gpu=json.loads((f/'gpu-build.json').read_text()); profile=gpu['turnip']['profile']
k=Path(json.loads((root/'port-full74/resolved.json').read_bytes())['output'])/'tree/build/plr-touch/plr-a829'
assert 'serial == 0x8290u - 1' in (k/'Ace6tA829Buffers.h').read_text()
kernel=k/'NativeAdrenoABI.h'
user=root/'work/turnip/Adreno740/NativeAdrenoABI.h'
sha=lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
assert profile['darwin_sha256']==sha(src)
assert profile['abi_header_sha256']==sha(user)
assert kernel.read_bytes()==(root/'port-full74/device/package/NativeAdrenoABI.h').read_bytes()
h=hashlib.sha256()
for p in sorted(g.rglob('*')):
 if p.is_file() and '.git' not in p.parts and p.relative_to(g).parts[0]!='tools' and p.suffix in ('.h','.mm','.cpp','.rs','.patch'):
  h.update(str(p.relative_to(g)).encode()); h.update(p.read_bytes())
assert gpu['metal_source_sha256']==h.hexdigest()
trust=json.loads((f.parents[1]/'turnip-trust.json').read_bytes())
for p, key in ((f,'NativeAdrenoMetal'),(f/'libvulkan_freedreno.dylib','libvulkan_freedreno.dylib')):
 sp.run(['codesign','--verify','--strict',p],check=True)
 sig=sp.run(['codesign','-dvvv',p],capture_output=True,text=True,check=True).stderr
 assert 'CDHash='+trust['cdhashes'][key] in sig
 print(key,trust['cdhashes'][key])
def declarations(p):
 s=re.sub(r'/\*.*?\*/','',p.read_text(),flags=re.S)
 return {name:re.sub(r'\s+',' ',body).strip() for name,body in re.findall(r'^struct (Native\w+)\s*\{(.*?)\};',s,re.S|re.M)}
ks, us=declarations(kernel),declarations(user)
common=sorted(set(ks)&set(us))
assert len(common)==23 and all(ks[n]==us[n] for n in common)
cpp=f'''#include <stdint.h>
namespace kernel {{
#include "{kernel}"
}}
#undef NATIVE_ADRENO_ABI_H
namespace user {{
#include "{user}"
}}
'''
for n in common:
 cpp+=f'static_assert(sizeof(kernel::{n})==sizeof(user::{n}));\n'
 cpp+=f'static_assert(alignof(kernel::{n})==alignof(user::{n}));\n'
names=re.findall(r'(NativeAdrenoMethod\w+) = (\d+)',kernel.read_text())
assert len(names)==19
for n, val in names:
 if int(val)>18: continue
 cpp+=f'static_assert(unsigned(kernel::{n})==unsigned(user::{n}));\n'
for n in ('AbiVersion','ParamsHostImport','ParamsOwnedCoherent','ParamsStatusPage','StatusPageType','StatusPageMagic','StatusPageVer','AbiMaxBuffers','AbiMetadataBytes','DeviceClientIova','DeviceCachedCoherent'):
 cpp+=f'static_assert(unsigned(kernel::NativeAdreno{n})==unsigned(user::NativeAdreno{n}));\n'
cpp+='''static_assert((kernel::NativeAdrenoParamsHostImport|kernel::NativeAdrenoParamsOwnedCoherent|kernel::NativeAdrenoParamsStatusPage)==35);
static_assert((35u & (user::NativeAdrenoParamsSubmitManifest | user::NativeAdrenoParamsSubmitManifestSeed))==0);
static_assert(sizeof(user::NativeAdrenoAbiSubmit)+8==3112);
static_assert(sizeof(user::NativeAdrenoAbiSubmitManifest)+8<=4096);
static_assert(sizeof(user::NativeAdrenoSharedStatus)==64);
'''
sp.run(['xcrun','--sdk','iphoneos','clang++','-target','arm64e-apple-ios18.6','-std=c++17','-Wall','-Werror','-fsyntax-only','-x','c++','-'],input=cpp,text=True,check=True)
print('PASS',len(common),'identical common structures, methods 1..18, matched source + staging checks')
