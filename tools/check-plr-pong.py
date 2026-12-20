#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Re-link the actual 22G100 XNU with isolated ABM/QRTR/PLR110 objects.
Requires the locked local source archives. No APFS or hardware I/O.
"""
from pathlib import Path
import argparse
import subprocess
import json
import runpy
import sys
import tempfile

if not __debug__:
    raise SystemExit('enable assertions')
b = runpy.run_path(str(Path(__file__).with_name('check-plr-bridge.py')))
require, names, sha = (b[k] for k in ('require', 'names', 'sha'))
pkg = b['ROOT']/'port-full74/device/package'
ace = b['ROOT']/'work/board/pinned/UniXNU-ace6t-ios27/board/package'
abi = {'_pong_modem_'+s for s in ('data_port_status','is_powered','is_ready','request_data_port')}


def verify(tmp, sources, full=False):
    target = b['Target'](tmp)
    report = dict(native=sha(target.kernel), collection=sha(target.built), archive=target.record['archive'],
                  source={tag:b['PINS'][tag][0] for tag in ('pong','qcom')}, units={},
                  installed=sorted(abi & target.external), baseline=target.link('baseline'))
    raw, qcom = (b['source_tree'](tag,sources,tmp) for tag in ('pong','qcom'))
    original = target.trailing.copy()
    def cc(label, path, dirs=(), strict=False):
        obj = tmp/(label+'.o')
        args = target.unit['args'].copy()
        args[args.index(target.unit['source'])] = str(path)
        args[args.index('-o')+1] = str(obj)
        proc = target.run(args+['-mgeneral-regs-only']+(['-Werror'] if strict else [])+
                          ['-I'+str(d) for d in dirs], target.recipe.parent)
        if proc.returncode:
            print(proc.stdout[:3500], file=sys.stderr)
            raise RuntimeError(label+' failed to compile')
        report['units'][label] = dict(source=sha(path), warnings=proc.stdout.count('warning:'),
                                      obj=sha(obj), size=obj.stat().st_size)
        return obj

    abm = cc('abm',raw/'PongBasebandService.cpp',[raw,qcom/'baseband',qcom/'ipa'])
    qrtr = cc('qrtr',raw/'PongModemQrtr.cpp',[raw])
    adapter = cc('runtime',pkg/'PlrModemRuntime.cpp',[pkg,ace],True)
    need = {s for s in names(abm,'-uj') if 'pong_modem_qrtr_' in s}
    require(len(need)==2 and need <= names(qrtr,'-gj') and abi <= names(adapter,'-gj'),
            'missing implementations or changed ABI')
    require(not (names(adapter,'-uj') & (abi|need)), 'adapter has unsatisfied board imports')
    # R59 already links the runtime into libPlrTouch. Exercise that real
    # archive if present. Never provide a duplicate definition or a stub.
    require(set(report['installed']) in (set(),abi), 'partial runtime in selected kernel')
    runtime = [] if report['installed'] else [str(adapter)]
    require(need & target.external in (set(),need), 'partial QRTR in current build')
    core = [] if need <= target.external else [str(qrtr)]
    report['installed_qrtr'] = not core
    for key, extra, expected in [('service',[],abi|need),('service_qrtr',core,abi),
                                  ('service_qrtr_runtime',core+runtime,set())]:
        target.trailing = original + extra
        row = report[key] = target.link(key,abm)
        missing = expected-target.external
        demangled = {subprocess.check_output(['xcrun','c++filt',s],text=True).strip()
                     if s.startswith('__Z') else s for s in missing}
        require(set(row['unresolved']) in (missing, demangled) and row['linked']==(not missing),key+' unexpected result '+str(row)+' expected '+str(missing))
        if row['linked']:
            require(abi|need <= names(tmp/(key+'.macho'),'-j'), key+' lost board symbols')
    if full:
        integrated(target,tmp,raw,abm,original,runtime,cc,report)
    target.verify()
    report.update(installed_abm=False,hardware_checked=False)
    return report


def integrated(target,tmp,raw,abm,original,runtime,cc,report):
    scripts = pkg.parent/'scripts'
    stage = tmp/'isolated'
    runpy.run_path(str(scripts/'plr_mpss_link.py'))['stage'](b['ROOT'], stage)
    report['adapted'] = runpy.run_path(str(scripts/'plr_mpss_pong.py'))['stage'](raw,stage)
    qrtr = cc('wire',stage/'PongModemQrtr.cpp',[stage],True)
    owner = cc('owner',pkg/'PlrMpssClient.cpp',[stage,pkg,raw,ace],True)
    forbidden = ('native_ufs_', 'vnode_', 'Sm8750ScmPas', 'Sm8750ScmAssign', 'copyout',
                 'copyin', 'IOLog', 'printf', 'sme_send', 'power_on', 'request_online')
    require(not any(w in name for name in names(owner,'-uj') for w in forbidden),
            'unexpected storage, power or log dependency')
    packaged = '_plr59_owner_bytes' in target.external
    require(packaged == report['installed_qrtr'], 'partial owner in current build')
    if packaged:
        hashes = target.record['checks']['peripherals']['adapted']
        for p in [*stage.iterdir(),pkg/'PlrMpssClient.cpp',pkg/'PlrModemRuntime.cpp',
                  *[pkg/k for k in hashes if k.endswith('.hpp') and (pkg/k).exists()]]:
            require(hashes[p.name]==sha(p)==sha(target.folder/'plr-peripherals'/p.name), 'stale '+p.name)
    report['installed_owner'] = packaged
    target.trailing = original + ([] if packaged else [str(qrtr),str(owner),*runtime])
    report['integrated'] = target.link('isolated',abm)
    require(report['integrated']['linked'], str(report['integrated']))
    symbols = names(tmp/'isolated.macho','-j')
    expected = {'_plr59_'+tag for tag in ('owner_bytes','mpss_auth','dpm','catalog','oem','bind','attach','poll','request','stop','qmux_bind','qmux_submit','qmux_take')}
    require(expected|abi|{'_plr_mpss_glink_send','_qcom_glink_send'} <= symbols,
            'isolated PLR110 integration missing symbols')
    report['integrated'].update(bytes=(tmp/'isolated.macho').stat().st_size,
                                required=sorted(expected),owner_imports=sorted(names(owner,'-uj')))
    report['package_headers'] = {h.name:sha(h) for h in sorted(pkg.glob('Plr*.hpp'))
                                 if h.name.startswith(('PlrMpss','PlrRmtfs','PlrMcfg','PlrModem'))}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sources',type=Path,default=b['SCRATCH']/'sources')
    parser.add_argument('--full',action='store_true',help='also link the PLR IPCRTR and file services')
    opt = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='plr-pong-') as d:
        print(json.dumps(verify(Path(d).resolve(),opt.sources,opt.full),indent=2))

if __name__ == '__main__':
    main()
