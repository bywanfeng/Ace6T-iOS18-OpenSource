"""Cross-check XnuPrelink output against the included native executable and donor."""
from verify import *
sys.path.insert(0,str(port/'XnuPrelink'))
from kc_image import Image
from collections import Counter
kc_dir=out/'kernel'
cache=root/'packages/d74ap/ipsw/22G100/kernelcache.decompressed'
reference=tree/'build/xnu/fileset-reference/mach.release.bcm2837.unstripped.noctf'
if sys.argv[1:] not in ([],['--diagnose']):raise SystemExit('Usage: verify-collection.py [--diagnose]')
failed=sys.argv[1:]==['--diagnose']
report=read(kc_dir/('kernel.failed.json' if failed else 'kernel.json'))
prelink=tomllib.loads(profile.read_text())['kernel']['prelink']
assert '--allow-missing' not in prelink['extra_args']
assert report['inputs']['native_sha256']==result['sha256']
assert report['reference_sha256']==sha(reference)
assert report['inputs']['kernelcache_sha256']==sha(cache)==hid['cache']
assert not report['stubbed'] and not report.get('allow_missing') and not report['stub_symbol']
product=kc_dir/'kernel.macho'
if failed:
    # Re-evaluate the *refused* candidate solely in memory. Never call write_candidate.
    assert not report['candidate_written'] and not report['mapping_complete'] and report['missing']
    from fileset_emit import emit_images
    identifier,address=prelink['early_security_init'].split('=')
    raw,details=emit_images(cache.read_bytes(),native.read_bytes(),read(kc_dir/'kernel.map.json'),prelink['roots'],
                            early_security_init={identifier:int(address,16)})
    assert details['missing']==report['missing'] and details['candidate_sha256']==report['candidate_sha256']
else:
    assert report['candidate_written'] and report['mapping_complete'] and not report['missing']
    raw=product.read_bytes()
assert hashlib.sha256(raw).hexdigest()==report['candidate_sha256']
final=Image(raw)
assert final.kind==12 and final.base==int(report['collection_base'],16)
from fileset_emit import dependency_closure,prelink_info
donor=Image(cache.read_bytes())
roots=tomllib.loads(profile.read_text())['kernel']['prelink']['roots']
closure=dependency_closure(donor,roots)
assert closure==set(report['closure'])
assert set(final.entries)==(closure & set(donor.entries))|{'com.apple.kernel'}
metadata={m['CFBundleIdentifier']:m for m in prelink_info(final)[1]['_PrelinkInfoDictionary']}
assert set(metadata)==closure
touch=metadata['com.apple.iokit.IOHIDEventDriverSafeBoot']['IOKitPersonalities']['HID Pointing/Consumer/System Control Driver']
assert touch['IOClass']=='IOHIDEventDriver' and touch['IOProviderClass']=='IOHIDInterface'
assert touch['CFBundleIdentifier']=='com.apple.iokit.IOHIDFamily'
assert {'DeviceUsagePage':13} in touch['DeviceUsagePairs'] and 'Transport' not in touch
for name in ('com.apple.kernel','com.apple.iokit.IOHIDFamily','com.apple.iokit.IOStorageFamily','com.apple.filesystems.apfs','com.apple.kec.corecrypto','com.apple.driver.AppleMobileFileIntegrity'):
    assert name in final.entries,name
assert len(final.entries)==sum(kind==0x80000035 for kind,at,n in final.commands)
for name,(va,off) in final.entries.items():
    member=Image(final.data,off)
    assert member.base==va,name
spans=sorted(final.mapped())
assert all(left[1]<=right[0] for left,right in zip(spans,spans[1:]))
branches=report['native_original_branches']
assert {v['symbol'] for v in branches}==expected and len(branches)==len(expected)
import_owners=Counter()
for entry in branches:
    addr=int(entry['source'],16)
    target_addr=int(entry['target'],16)
    assert target_addr==int(plr_imports[entry['symbol']],16)
    bti,insn=struct.unpack('<II',final.read(addr-4,8))
    assert bti==0xd503245f and insn>>26==5
    delta=(insn&0x3ffffff)
    if delta>=1<<25:delta-=1<<26
    assert addr+delta*4==target_addr
    owner=entry['owner']
    assert owner==(accel['owner'] if entry['symbol'] in accel_functions else aes['owner'] if entry['symbol'] in aes_functions else watchdog['owner'] if entry['symbol'] in wd_functions else 'com.apple.driver.ApplePMGR' if entry['symbol'] in power_functions else 'com.apple.iokit.IOSurface' if entry['symbol'] in surface_functions else
        'com.apple.iokit.IOMobileGraphicsFamily' if entry['symbol'] in display_functions else 'com.apple.iokit.IOHIDFamily')
    family=Image(final.data,final.entries[owner][1])
    assert any(s['name']=='__TEXT_EXEC' and s['va']<=target_addr<s['va']+s['size'] for s in family.segments)
    import_owners[owner]+=1
fixups=final.fixups()
assert len(fixups)>0
embedded=Image(final.data,final.entries['com.apple.kernel'][1])
family=Image(final.data,final.entries['com.apple.iokit.IOHIDFamily'][1])
got,=[s for s in embedded.sections if (s['segment'],s['name'])==('__DATA_CONST','__got')]
sites={site:fixups[site] for site in range(got['va'],got['va']+got['size'],8) if site in fixups}
hid_data={}
for name,segment in [('__ZN11IOHIDDevice10gMetaClassE','__DATA'),('__ZTV11IOHIDDevice','__DATA_CONST')]:
    target=int(hid['bindings'][name],16)
    source,=[site for site,info in sites.items() if info==(target,0,None,None,None)]
    assert family.section(target)['segment']==segment
    pointer_word,=struct.unpack('<Q',final.read(source,8))
    assert not pointer_word>>63 and (pointer_word>>30)&3==0 and final.base+(pointer_word&0x3fffffff)==target
    hid_data[hex(source)]=hex(target)
assert hid_data==report['statistics']['plr_hid_data']
display_member=Image(final.data,final.entries['com.apple.iokit.IOMobileGraphicsFamily'][1])
display_got={}
for name in legacy_data:
    target=int(plr_imports[name],16)
    source,=[site for site,info in sites.items() if info==(target,0,None,None,None)]
    section=display_member.section(target)
    segment,sub=('__DATA_CONST','__const') if name.startswith('__ZTV') else ('__DATA','__common')
    assert (section['segment'],section['name'])==(segment,sub)
    word,=struct.unpack('<Q',final.read(source,8))
    assert not word>>63 and (word>>30)&3==0 and final.base+(word&0x3fffffff)==target
    display_got[hex(source)]=hex(target)
assert display_got==report['statistics']['plr_display_data'] and not (set(display_got)&set(hid_data))
assert import_owners[watchdog['owner']]==len(wd_functions)==11
wd_member=Image(final.data,final.entries[watchdog['owner']][1])
wd_target=int(plr_imports[wd_meta],16)
assert wd_member.section(wd_target)['name']=='__common'
wd_site,=[p for p,v in sites.items() if v==(wd_target,0,None,None,None)]
wd_got={hex(wd_site):hex(wd_target)}
assert wd_got==report['statistics']['plr_watchdog_data']
assert import_owners[aes['owner']]==len(aes_functions)
aes_target=int(plr_imports[aes_meta],16)
assert Image(final.data,final.entries[aes['owner']][1]).section(aes_target)['name']=='__common'
aes_site,=[p for p,v in sites.items() if v==(aes_target,0,None,None,None)]
aes_got={hex(aes_site):hex(aes_target)}
assert aes_got==report['statistics']['plr_aes_data']
assert import_owners[accel['owner']]==len(accel_functions)
accel_target=int(plr_imports[accel_meta],16)
assert Image(final.data,final.entries[accel['owner']][1]).section(accel_target)['name']=='__common'
accel_site,=[p for p,v in sites.items() if v==(accel_target,0,None,None,None)]
accel_got={hex(accel_site):hex(accel_target)}
assert accel_got==report['statistics']['plr_accel_data']
assert metadata['com.apple.security.AppleImage4']['IOKitPersonalities']['AppleImage4']['IONameMatch']=='defaults'
# The board firmware must survive prelink byte-for-byte in the kernel's
# non-executable data. No relocated pointers are allowed inside these blobs.
km=Image(final.data,final.entries['com.apple.kernel'][1])
fwseg,=[seg for seg in km.segments if seg['name']=='__DATA']
assert struct.unpack_from('<I',final.data,fwseg['command_offset']+60)[0]&4==0
fwbytes=final.read(fwseg['va'],fwseg['filesize'])
for file,checksum in gpu['firmware'].items():
    fw=(root/'device/gpu'/file).read_bytes()
    assert hashlib.sha256(fw).hexdigest()==checksum
    if file.endswith('.mbn'):
        pos=struct.unpack_from('<I',fw,28)[0]
        for idx in range(3):
            ph=struct.unpack_from('<8I',fw,pos+idx*32)
            assert fw[ph[1]:ph[1]+ph[4]] in fwbytes
    else:
        assert fwbytes.count(fw)==1,file
assert b'PLR A829 frame=' in raw and b'PLR SMP all-ready=' in raw
assert b'SoftwareAES: IOAESAccelerator registered' in raw
assert final.read(0xfffffff008fa471c,4)==donor.read(0xfffffff008fa471c,4)==bytes.fromhex('01008092')
# Compare the original clock check at D74AP's MMIO driver. Only widen
# the RHS multiply. Branches to both the success and failure paths stay intact.
at=int(watchdog['clock_site'],16)
assert Image(final.data,final.entries[watchdog['watchdog']][1]).section(at)['name']=='__text'
assert donor.read(at-8,20).hex()=='e8274729c87e089b297d171b1f0109eba1790054'
assert final.read(at-8,20)==donor.read(at-8,8)+struct.pack('<I',0x9bb77d29)+donor.read(at+4,8)
assert report['statistics']['plr_timer_clock']=='19.2MHz 64-bit product'
from kc_image import scan
op=0xfffffff0088936d4
wd_calls,wd_refs,wd_shape=scan(final.read(op,640),op)
assert (wd_refs,wd_shape)==scan(donor.read(op,640),op)[1:]
wd_targets={p:t for p,t,_ in wd_calls}
wd_syms=Image(final.data,final.entries['com.apple.kernel'][1]).symbols()
assert '__ZN12IOUserClient18clientHasPrivilegeEPvPKc' in wd_syms[wd_targets[op+0x84]]
assert '__ZN12IOUserClient21copyClientEntitlementEP4taskPKc' in wd_syms[wd_targets[op+0x98]]
assert import_owners['com.apple.driver.ApplePMGR']==4
pmgr=Image(final.data,final.entries['com.apple.driver.ApplePMGR'][1])
pm_meta=int(plr_imports[power_meta],16)
assert (pmgr.section(pm_meta)['segment'],pmgr.section(pm_meta)['name'])==('__DATA','__common')
pmsite,=[p for p,v in sites.items() if v==(pm_meta,0,None,None,None)]
power_got={hex(pmsite):hex(pm_meta)}
assert power_got==report['statistics']['plr_power_data'] and not set(power_got)&(set(hid_data)|set(display_got))
# Original target nub and its consumer must still use the same platform ABI.
for at,size in [(0xfffffff0092927b0,68),(0xfffffff009290714,64),(0xfffffff0091adf20,20)]:
    assert final.read(at,size)==donor.read(at,size)
assert import_owners['com.apple.iokit.IOMobileGraphicsFamily']==194
assert import_owners['com.apple.iokit.IOSurface']==9
assert import_owners['com.apple.iokit.IOHIDFamily']==50
assert not report['loadable'] and not report['runtime_qualified']
# Recompute from the emitted, relocated bytes for each module that carries this field.
integrity={}
for bundle,(_,off) in final.entries.items():
    member=Image(final.data,off)
    seals=[s for s in member.sections if s['name']=='__fips_hmacs']
    if not seals:continue
    seal,=seals
    code,=[s for s in member.sections if (s['segment'],s['name'])==('__TEXT_EXEC','__text')]
    computed=hmac.digest(b'\0',final.read(code['va'],code['size']),'sha256')
    assert final.read(seal['va'],seal['size'])==computed,bundle
    integrity[bundle]=computed.hex()
assert integrity=={**report['statistics']['component_hmacs'],'com.apple.kernel':report['statistics']['corecrypto_hmac_sha256']}
assert 'com.apple.kec.corecrypto' in integrity
assert report['statistics']['native_chain_sites']+report['statistics']['kext_chain_sites_kept']==len(fixups)
proof={}
if not failed:
    from bisect import bisect_right
    from fileset_emit import reviewed_sites
    from collections import Counter
    members=sorted(region for va,offset in final.entries.values() for region in Image(final.data,offset).mapped())
    assert all(a[1]<=b[0] for a,b in zip(members,members[1:]))
    def inside(x,n=1):
        i=bisect_right(members,(x,1<<64))-1
        return i>=0 and members[i][0]<=x and x+n<=members[i][1]
    assert all(inside(at,8) and inside(v[0]) for at,v in fixups.items())
    assert int(report['collection_slide'],16)==0
    # Independently check root fixup metadata at native and retained extension sites.
    # Original-family GOT imports are checked individually above.
    layout=report['statistics']['segment_layout']
    def relocated(x):
        s,=[s for s in executable.segments if s['va']<=x<s['va']+s['size']]
        return int(layout[s['name']]['new'],16)+x-s['va']
    assert set(wd_got).isdisjoint(hid_data|display_got|power_got)
    assert set(aes_got).isdisjoint(hid_data|display_got|power_got|wd_got)
    assert set(accel_got).isdisjoint(hid_data|display_got|power_got|wd_got|aes_got)
    verified={int(at,16) for at in (hid_data|display_got|power_got|wd_got|aes_got|accel_got)}
    for old,record in executable.fixups().items():
        point=relocated(old)
        assert point not in verified and fixups[point][1:]==record[1:]
        verified.add(point)
    native_sites=len(verified)
    assert native_sites==report['statistics']['native_chain_sites']
    previous=donor.fixups()
    pairmap=read(kc_dir/'kernel.map.json')
    assert pairmap['inputs']==report['inputs']
    site_overrides=reviewed_sites(pairmap['inputs'],executable,0)
    bindings={int(addr,16):v for kind in ['functions','data'] for addr,v in pairmap[kind].items()}
    kernel_ranges=Image(donor.data,donor.entries['com.apple.kernel'][1]).mapped()
    methods=Counter()
    for at in fixups.keys()-verified:
        before=previous[at]
        after=fixups[at]
        assert before[1:]==after[1:]
        if any(a<=before[0]<b for a,b in kernel_ranges):
            if at in site_overrides:
                dest,how=site_overrides[at],'reviewed-site'
            else:
                entry=bindings[before[0]]
                dest,how=int(entry['native'],16),entry['how']
            assert after[0]==relocated(dest)
            methods[how]+=1
        else:
            assert after[0]==before[0]
    assert sum(methods.values())==report['statistics']['kext_pointers_rebound']
    proof=dict(pac_slots=sum(r[1] for r in fixups.values()),verified_owners=len(fixups),
        verified_extension_pointers=len(fixups)-native_sites,extension_rebinding_methods=dict(methods),
        rejected_pairing_proposals=pairmap['stats']['conflicts'])
    # Decode immediate B and BL directly, without taking addresses from the emitter log.
    from fileset_emit import inline_data_ranges
    branch_counts=Counter()
    used=set()
    competing={}
    disputed={int(v['orig'],16) for v in pairmap['conflicts'] if v.get('kind')=='double-bind'}
    for at in fixups.keys()-verified:
        if previous[at][0] in disputed:competing.setdefault(previous[at][0],[]).append(at)
    for name in final.entries:
        if name=='com.apple.kernel':continue
        image=Image(donor.data,donor.entries[name][1])
        for s in image.segments:
            if s['name']!='__TEXT_EXEC' or not s['filesize']:continue
            blob=donor.read(s['va'],s['filesize'])
            updated=final.read(s['va'],s['filesize'])
            pools=inline_data_ranges(blob)
            for start,end in pools:assert blob[start:end]==updated[start:end]
            for i,(word,) in enumerate(struct.iter_unpack('<I',blob)):
                if word&0x7c000000!=0x14000000 or any(a<=i*4<b for a,b in pools):continue
                pc=s['va']+i*4
                old=pc+((word&0x1ffffff)-(word&0x2000000))*4
                new,=struct.unpack_from('<I',updated,i*4)
                if not any(a<=old<b for a,b in kernel_ranges):
                    assert word==new
                    continue
                used.add(old)
                if old in disputed:competing.setdefault(old,[]).append(pc)
                if pc in site_overrides:
                    dest,how=site_overrides[pc],'reviewed-site'
                else:
                    info=bindings[old]
                    dest,how=int(info['native'],16),info['how']
                assert word>>26==new>>26
                assert pc+((new&0x1ffffff)-(new&0x2000000))*4==relocated(dest)
                branch_counts[how]+=1
    assert sum(branch_counts.values())==report['statistics']['branches_rebound'],branch_counts
    proof['verified_extension_branches']=sum(branch_counts.values())
    proof['extension_branch_methods']=dict(branch_counts)
    proof['unique_branch_targets']=len(used)
    proof['branch_targets_with_competing_match']=len({int(v['orig'],16) for v in pairmap['conflicts'] if v.get('kind')=='double-bind'} & used)
    candidates={}
    for proposal in pairmap['conflicts']:
        if proposal.get('kind')!='double-bind':continue
        old=int(proposal['orig'],16)
        if old in bindings:
            candidates.setdefault(old,set()).add(int(proposal['native'],16))
    owners={}
    for name,(_,at) in final.entries.items():
        if name=='com.apple.kernel':continue
        image=Image(final.data,at)
        for seg in image.segments:
            for orig,records in competing.items():
                if any(seg['va']<=site<seg['va']+seg['size'] for site in records):
                    owners.setdefault(orig,[]).append(name)
    syms=executable.symbols()
    details={}
    for orig,addresses in competing.items():
        if orig in candidates:
            chosen=bindings[orig]
            opposed=sorted({s for tgt in candidates[orig] for s in syms.get(tgt,[]) if tgt!=int(chosen['native'],16)})
            if opposed:details[hex(orig)]=dict(chosen=chosen['name'],evidence=chosen['how'],also_proposed=opposed,owners=sorted(set(owners[orig])),sites=len(addresses))
    proof['competing_names']=details
    kpi=set((reference.resolve().parent/'public-kpi.exp').read_text().splitlines())
    link=read(reference.resolve().parent/'comparison.json')
    assert link['sha256']==sha(reference) and len(kpi)==link['exports']
    for addr,record in details.items():
        record['exported_candidates']=sorted(set([record['chosen'],*record['also_proposed']]) & kpi)
        record['resolved_by_runtime_test']=False
    proof['kpi_exports']=len(kpi)
    proof['comparison_only_omitted_exports']=len(link['absent'])
    proof['order_inferred_calls']=branch_counts.get('reference-order',0)
    proof['order_inferred_pointers']=methods.get('reference-order',0)
    from fileset_shape import checked_shape
    from kc_image import scan
    sample=Image(reference.read_bytes())
    old_kernel=Image(donor.data,donor.entries['com.apple.kernel'][1])
    rsymbols={nm:v for v,names in sample.symbols().items() for nm in names}
    starts={obj:sorted(obj.function_starts()) for obj in (sample,old_kernel)}
    def evidence(image,va):
        addresses=starts[image]
        length=addresses[bisect_right(addresses,va)]-va
        buf=image.read(va,length)
        shape=checked_shape(buf,va)[0]
        digest=hashlib.sha256(struct.pack('<%dI'%len(shape),*shape)).hexdigest()
        calls,refs,_=scan(buf,va)
        strings={image.cstring(a) for _,a,_ in refs if image.cstring(a)}
        return dict(bytes=length,relative_shape=digest,calls=len(calls)),strings
    for addr,r in details.items():
        owner,e1=evidence(old_kernel,int(addr,16))
        r['original']=owner
        r['comparison']={}
        for name in r['exported_candidates']:
            candidate,e2=evidence(sample,rsymbols[name])
            r['comparison'][name]=dict(**candidate,shared_literal_count=len(e1&e2),same_normalized_shape=owner==candidate)
        match=r['comparison'].get(r['chosen'])
        if not match or not (match['same_normalized_shape'] or match['shared_literal_count']>=2):
            raise AssertionError('Missing supporting evidence for '+r['chosen'])
        if len(r['exported_candidates'])>1:
            assert [nm for nm,q in r['comparison'].items() if q['same_normalized_shape']]==[r['chosen']]
audit=dict(proof=proof,file=None if failed else str(product.relative_to(root)),sha256=report['candidate_sha256'],bytes=len(raw),
  mapping_complete=report['mapping_complete'],candidate_written=report['candidate_written'],
  format='MH_FILESET',native_sha256=result['sha256'],fileset_entries=len(final.entries),metadata_entries=len(metadata),hid_usage_page=13,root_fixups=len(fixups),
  code_integrity=integrity,verified_branches=dict(import_owners),verified_hid_data=hid_data,verified_display_data=display_got,verified_pmgr_data=power_got,verified_watchdog_data=wd_got,verified_aes_data=aes_got,verified_accel_data=accel_got,missing=sum(sum(group.values()) for group in report["missing"].values()),stubbed=0,boot_verified=False)
(port/('refused.json' if failed else 'collection.json')).write_text(json.dumps(audit,indent=2)+'\n')
print(json.dumps(audit,indent=2))
if failed:sys.exit('REFUSED: unresolved references, no output image')
