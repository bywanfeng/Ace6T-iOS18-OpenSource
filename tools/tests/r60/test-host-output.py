#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise private diagnostic output without importing a live device selection."""
import ast
from datetime import datetime
import json
import os
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
from unittest.mock import patch
root=Path(__file__).resolve().parents[3]
base=root/'work/full74'
sys.path.insert(0,str(base))
import portlog

def function(path,name,namespace=None):
    code=ast.parse(path.read_text())
    fn,=[n for n in code.body if isinstance(n,ast.FunctionDef) and n.name==name]
    env=dict(namespace or {})
    exec(compile(ast.Module(body=[fn],type_ignores=[]),str(path),'exec'),env)
    return env[name]

canary='FAKE-CANARY-01'
sample=b'  timed out\n'+canary.encode()+b'\xff'+b'x'*2000+b'\r\n  '
def synthetic(cmd,**opts):
    assert cmd==[Path('/synthetic/unused')] and opts['capture_output']
    if opts['text']: return SimpleNamespace(returncode=1,stdout=' control ',stderr='\n')
    return SimpleNamespace(returncode=1,stdout=sample[:6],stderr=sample[6:])
call=function(base/'selected.py','call',dict(SDK=Path('/synthetic'),os=os,sp=SimpleNamespace(run=synthetic)))
diagnostic=function(base/'roundtrip.py','diagnostic_text')
assert call('unused')==(1,'control')
rc,value=call('unused',preserve_output=True)
assert rc and value==sample
assert json.loads(json.dumps(diagnostic(value,canary,True))).encode('utf8','surrogateescape')==sample
assert len(diagnostic(value,canary,False))==400 and canary not in diagnostic(value,canary,False)
stamp=datetime.now().astimezone().replace(microsecond=0)
when=stamp.isoformat()
row=(stamp.strftime('%Y-%m-%d %H:%M:%S.000')+' host kernel[0:afe] HS01@14100000: '+
     'AppleUSBHostPort::destroying 0x18d1/d00d/'+canary+' SN:'+canary)
token='abc0000000000bad'
for local in (False,True):
    with tempfile.TemporaryDirectory() as tmp:
        folder=Path(tmp)/token
        folder.mkdir()
        # The fixture is isolated, never a submitted image or hardware run.
        (folder/'SIMULATION.txt').write_text('Synthetic macOS HS01 output test only')
        meta={'boot.json':dict(nonce=token,machine='PLR110',build='22G100',donor='D74AP',
                    payload=dict(kernel_args=['plr-ui-lag=1'],gpuaddon_checks=dict(local_ui=local))),
              'hs01.json':dict(boot_id=token,host_log='synthetic.json',origin=when,events=[dict(event='start')]),
              'submitted.json':dict(requested_nonce=token,image='synthetic',log='synthetic.json',when=when),
              'synthetic.json':dict(requested_nonce=token,image='synthetic',events=[[when,'temporary_boot',{'rc':0}]])}
        for name,d in meta.items(): (folder/name).write_text(json.dumps(d))
        with patch.object(portlog.subprocess,'check_output',return_value=row+'\n') as fake:
            assert portlog.connection_log(folder)==[]
            assert fake.call_count==1
        body=(folder/'usb-host.log').read_text()
        assert (canary in body)==local and ('[redacted]' in body)!=local
        if local: assert body==row+'\n'
print('PASS private host diagnostics, 2 KiB invalid-UTF8 round trip, HS01 original output, standard profile compatibility')
