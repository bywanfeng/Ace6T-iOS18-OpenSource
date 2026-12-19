"""Build the nuwa original-provider adapter against the D74AP 22G100 PMGR ABI."""
from plr_build import *
import re,struct
a=BoardArchive('ShengPlatformPower','sheng-platform-power')
spec=project/'work/full74/evidence/pmgr-122817/d74ap.json'
assert sha(spec)=='0d4c1b451e6bd39933c17926ab61a00074d5f5b8a58b4eeef46f42a6db0349ea'
abi=json.loads(spec.read_text())
src=project/'work/ios18/nuwa-locked/package/ShengPlatformPower.cpp'
assert sha(src)=='39bf17a526ebdb94969eca6f9e11afd845af88ad0ad4a52d2798055c6157239e'
# The original nub dispatches the two platform-word operations. Other operations
# without a Qualcomm backend must remain unavailable, especially Apple CPU power.
slots=abi['slots']
assert len(slots)==350 and (abi['read_slot'],abi['write_slot'])==(323,324)
header='''#pragma once
#include <IOKit/IOPMGR.h>
class ApplePMGR : public IOPMGR {
 OSDeclareAbstractStructors(ApplePMGR)
 unsigned char originalPrivate[0x56eb8-sizeof(IOPMGR)];
public:
'''
body=''
for i in range(177,len(slots)):
    if i==323:
        header+=' virtual uint32_t readAon()=0;\n'
        body+=' uint32_t readAon() override { return plrReadBootWord(); }\n'
    elif i==324:
        header+=' virtual void writeAon(uint64_t)=0;\n'
        body+=''' void writeAon(uint64_t value) override {
        if (value >> 32) unavailable(324);
        const uint32_t word=static_cast<uint32_t>(value);
        __atomic_store_n(&bootWord,word,__ATOMIC_RELEASE);
        IOLog("PLR PMGR volatile word written, readback=%x\\n",plrReadBootWord());
    }
'''
    else:
        header+=f' virtual void opaque{i}()=0;\n'
        body+=f' void opaque{i}() override {{ unavailable({i}); }}\n'
(a.out/'OriginalPMGRABI.h').write_text(header+'};\nstatic_assert(sizeof(ApplePMGR)==0x56eb8,"D74 storage");\n')
(a.out/'GuardedPMGRSlots.inc').write_text(body)
# Keep upstream class registration, factory, provider identity and publication.
# Only a single cold boot is supported. No Apple clocks or persistent state.
s=src.read_text()
def change(old,new):
    global s
    assert s.count(old)==1,old
    s=s.replace(old,new)
s=s[:s.index('// Board-side')] + '''// PLR110 port of nuwa ShengPlatformPower, original D74AP nub and boot-local storage.
static unsigned bootWord;
// The original nub owns the public virtual call. Internal accounting reads
// our own storage without dispatch through a locally named ABI placeholder.
static inline unsigned plrReadBootWord() {
    return __atomic_load_n(&bootWord,__ATOMIC_ACQUIRE);
}
''' + s[s.index('#include "OriginalPMGRABI.h"'):]
s=s.replace('0x4b8a8','0x56eb8')
change('void sheng_original_pmgr_nub_write(IOService *, uint64_t);','void sheng_pmgr_run(void);')
change('void sheng_pmgr_checkpoint(void) { __asm__ volatile("" ::: "memory"); }',
'''void sheng_pmgr_checkpoint(void) {
    IOLog("PLR PMGR stage=%u status=%x bound=%u registered=%u\\n",
          unsigned(sheng_pmgr_observation[0]), unsigned(sheng_pmgr_observation[1]),
          unsigned(sheng_pmgr_observation[13]),unsigned(sheng_pmgr_observation[14]));
  }''')
change('if (!PE_parse_boot_argn("pmgr", &mode, sizeof(mode)) || !mode) return;',
       'if (!PE_parse_boot_argn("pmgr", &mode, sizeof(mode)) || mode!=2) return;')
change('description->setName("sheng-platform-power");','description->setName("plr110-platform-power");')
# Do not pre-set a word for the consumer. The real caller owns all writes.
s=s[:s.index('    sheng_original_pmgr_nub_write(nub,')] + s[s.index('    sheng_pmgr_observation[13] ='):]
change('if (value != 0xffffffff || sheng_pmgr_observation[8] != 0xffffffff ||','if (value != plrReadBootWord() ||')
change('    if (mode == 3) provider->disableCPUCore(1);\n','')
# The daemon requests the primary power registry entry before its first
# watchdog selector. Expose the actual volatile power provider. No PMU NVRAM.
change('      provider->registerService(kIOServiceSynchronous);',
       '      if (!provider->setProperty("IOPMUPrimary",1ULL,32)) break;\n'
       '      provider->registerService(kIOServiceSynchronous);')
source=a.out/'ShengPlatformPower.cpp'
source.write_text(s)
# Generate arm64e assembly for our own subclass. The non-public method names are
# opaque; use the actual D74 arm64e ABI descriptors for each extension slot.
# No member code, function target, inherited slot or signing mode is replaced.
def adapter(assembly):
    # 4CA4 used the compiler's provisional name at two local call sites.
    # Both are invalid for a D74AP-dispatched provider. Reject any recurrence.
    assert not re.search(r'movk\s+x\d+,\s*#(?:46138|0xb43a),\s*lsl\s*#48',assembly,re.I)
    mark='__ZTV18ShengPlatformPower:'
    assert assembly.count(mark)==1
    start,table=assembly.split(mark)
    lines=table.splitlines(True)
    n=0
    for j,line in enumerate(lines):
        m=re.search(r'\.quad\s+(\S+)@AUTH\(ia,(\d+),addr\)',line)
        if not m:
            if n: break
            continue
        if n<177:
            assert int(m[2])==slots[n],(n,m[1],m[2],slots[n])
        else:
            assert '18ShengPlatformPower' in m[1],(n,m[1])
            assert ('readAon' if n==323 else 'writeAon' if n==324 else 'opaque'+str(n)) in m[1]
            lines[j]=line[:m.start(2)]+str(slots[n])+line[m.end(2):]
        n+=1
    assert n==len(slots),(n,table[:230])
    return start+mark+''.join(lines)
obj=a.compile(source,late=True,assembly_adapter=adapter)
methods=dispatch(obj,'__ZTV18ShengPlatformPower')
assert len(methods)==350
for i,(symbol,attr) in enumerate(methods):
    assert attr==(1,0,slots[i],1) and 'pure_virtual' not in symbol,(i,symbol,attr)
    if i>=168: assert 'ShengPlatformPower' in symbol
imports=abi['imports']
undefined=set(output('nm','-uj',obj).splitlines())
actual={n for n in undefined if '9ApplePMGR' in n or n.startswith('_sheng_original_')}
assert actual==set(imports),actual
# D74AP uses the original watchdog service and client. Only its IODevice
# clock, private device pages and interrupt sources are supplied by this board.
wd_spec=project/'work/full74/evidence/watchdog-081645/provider.json'
assert sha(wd_spec)=='2b5c375d4bcdd4c96000691cf921564d419dc14217e1908c42dac23980691c73'
wd=json.loads(wd_spec.read_text())
assert wd['kernelcache']==abi['kernelcache'] and wd['parent_size']==216
header="""#pragma once
class AppleARMIODevice : public IOService {
    OSDeclareAbstractStructors(AppleARMIODevice)
    unsigned char storage[0xd8-sizeof(IOService)];
public:
"""
# The other nine inherited virtuals are forwarded as-is to AppleARMPlatform.
# No locally generated call sites use their private ABI.
for i in range(168,178):
    if i==170: header+='    virtual uint64_t clockFrequency(unsigned index)=0;\n'
    else: header+=f'    virtual void platform{i}() __asm__("_plr_wd_nub_{i}");\n'
(a.out/'PlrClockABI.h').write_text(header+'};\nstatic_assert(sizeof(AppleARMIODevice)==0xd8,"D74AP IODevice");\n')
def watchdog_abi(assembly):
    mark='__ZTV16PlrWatchdogClock:'
    start,table=assembly.split(mark)
    lines=table.splitlines(True)
    n=0
    for i,line in enumerate(lines):
        m=re.search(r'\.quad\s+(\S+)@AUTH\(ia,(\d+),addr\)',line)
        if not m:
            if n:break
            continue
        disc=wd['slots'][n]
        if n<168:
            assert int(m[2])==disc,(n,m[1],m[2],disc)
        else:
            if n==170: assert 'PlrWatchdogClock' in m[1] and 'clockFrequency' in m[1]
            else: assert m[1]==f'_plr_wd_nub_{n}',(n,m[1])
            lines[i]=line[:m.start(2)]+str(disc)+line[m.end(2):]
        n+=1
    assert n==len(wd['slots'])==178,n
    return start+mark+''.join(lines)
wd_obj=a.compile(kit/'PlrWatchdog.cpp',late=True,assembly_adapter=watchdog_abi)
wd_methods=dispatch(wd_obj,'__ZTV16PlrWatchdogClock')
assert len(wd_methods)==178
for i,(symbol,attr) in enumerate(wd_methods):
    assert attr==(1,0,wd['slots'][i],1) and 'pure_virtual' not in symbol,(i,symbol,attr)
wd_symbols={n for n in output('nm','-uj',wd_obj).splitlines() if '16AppleARMIODevice' in n or n.startswith('_plr_wd_')}
assert wd_symbols==set(wd['imports']),(wd_symbols,set(wd['imports']))
from plr_aes import build_aes
aes=build_aes(a,abi['kernelcache'])
text='.text\n.p2align 2\n'
addresses=''
for name,v in (imports|wd["imports"]|aes['imports']).items():
    direct=name in ('__ZN9ApplePMGR10gMetaClassE','__ZN16AppleARMIODevice10gMetaClassE','__ZN16IOAESAccelerator10gMetaClassE')
    target=name if direct else name+'.original'
    addresses+=f'.globl {target}\n.set {target}, {v}\n'
    if not direct:text+=f'.globl {name}\n{name}:\n bti c\n b {target}\n'
for stem,block in [('PlrPowerCalls',text),('PlrPowerAddresses',addresses)]:
    asm=a.out/(stem+'.S')
    asm.write_text(block)
    dest=asm.with_suffix('.o')
    sp.run(['xcrun','clang','-target',TRIPLE,'-mkernel','-isysroot','/','-c',asm,'-o',dest],check=True)
    a.objects.append(dest)
a.archive(virtual_methods=len(methods),imports=imports,watchdog=wd,aes=aes,cache=abi['kernelcache'],source=sha(src),abi=sha(spec))
