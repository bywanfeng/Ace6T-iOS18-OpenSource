#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Verify a real FAT payload, native kernel and installed board archive together."""
import contextlib
import hashlib
import io
import json
from pathlib import Path
import runpy
import subprocess

if not __debug__:
    raise SystemExit('assertions required')
root=Path(__file__).resolve().parents[3]
out=io.StringIO()
with contextlib.redirect_stdout(out):
    d=runpy.run_path(str(root/'tools/tests/r58/test-image.py'))
info=json.loads(out.getvalue())
k,folder=d['k'],d['folder']
assert info['dormant_client'] and not info['active_modem_client']
assert b'PLR radio v2 sample=%u auth=%u ready=%u port_errno=%d' in k
assert b'/rfs/readonly/firmware/image/modem_oem/qdsp6_oemsw.mbn' in k
for token in (b'Pong call-SMS wire',b'Pong registration wire',b'PongModem: physical peer',
              b'pong_modem_request_online',b'PongLowDma',b'PongModemRuntime.cpp',b'PongBasebandService.cpp',
              b'AppleBasebandManagerTransport',b'PLR58OFF'):
    assert token not in k,token
sha=lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
build=d['build']/'tree/build/plr-touch'
record=json.loads((build/'build.json').read_bytes())
assert record['archive']==sha(build/'libPlrTouch.a')
collection=json.loads((root/'port-full74/collection.json').read_bytes())
assert k==(root/collection['file']).read_bytes()
assert hashlib.sha256(k).hexdigest()==collection['sha256']==info['kernel_sha256']
native=json.loads((root/'port-full74/native.json').read_bytes())
assert native['archives']['PlrTouch']['sha256']==record['archive']
assert sha(root/native['native'])==native['sha256']
syms=set(subprocess.check_output(['nm','-gj',root/native['native']],text=True).splitlines())
required={'_plr59_'+key for key in ('attach','bind','catalog','dpm','mpss_auth','oem','owner_bytes','poll',
                                     'qmux_bind','qmux_submit','qmux_take','request','stop')}
required.update({'_pong_modem_'+key for key in ('is_powered','is_ready','request_data_port','data_port_status')})
required.update({'_plr_mpss_glink_poll','_plr_mpss_glink_send','_qcom_glink_send'})
for key in ('pong_modem_qrtr_send','pong_modem_qrtr_delete_client'):
    match,=[s for s in syms if key in s]
    required.add(match)
assert required<=syms and all(n.encode() in k for n in required)
board=root/'port-full74/device'
for name,digest in record['checks']['peripherals']['adapted'].items():
    assert digest==sha(build/'plr-peripherals'/name)
    if name.startswith(('PlrMpss','PlrModem','PlrRmtfs','PlrMcfg')) and (board/'package'/name).exists():
        assert digest==sha(board/'package'/name)
objects={}
for name in ('PlrMpssClient.o','PongModemQrtr.o','PlrModemRuntime.o','Ace6tPmicPower.o'):
    obj=build/name
    assert record['objects'][name]==sha(obj)
    members=subprocess.check_output(['xcrun','ar','p',build/'libPlrTouch.a',name])
    assert members==obj.read_bytes()
    objects[name]=sha(obj)
    imports=set(subprocess.check_output(['nm','-uj',obj],text=True).splitlines())
    if name=='Ace6tPmicPower.o':
        assert {s for s in imports if s.startswith('_plr59_')}=={'_plr59_owner_bytes'}
        assert '_pong_modem_request_data_port' not in imports
    else:
        assert not any(word in sym for sym in imports for word in
                       ('IOLog','printf','native_ufs_','vnode_','Sm8750ScmPas','Sm8750ScmAssign','thread_start',
                        'IOService','ioremap','ml_io_map','copyout','copyin','IOMapper','ipcc_send'))
        assert '__mod_init_func' not in subprocess.check_output(['otool','-l',obj],text=True)
for boot,digest in [('da5205508c18e746','bf59ead2f0e6e286feec50cdda12f9ac60d7aa2b3028a5d6505e2474460af312'),
                    ('a05710eb8a8e075d','ae4339fd22f1a01180351881f9143fb770a3d31096afc720dd25b3ba15a3addf')]:
    ref=folder.parent/boot/'boot.img'
    if ref.exists():
        assert sha(ref)==digest
info.update(native=native['sha256'],board_archive=record['archive'],objects=objects,
            required_symbols=len(required),installed_abm=False,auto_start=False,
            installed_mpss_firmware=False,authentication='unverified')
print(json.dumps(info,indent=2))
