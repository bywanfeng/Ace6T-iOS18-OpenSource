# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Only complete typed observations leave the host-side filter."""
from pathlib import Path
import runpy

if not __debug__:
    raise SystemExit('assertions required')
root=Path(__file__).resolve().parents[3]
filter_type=runpy.run_path(str(root/'work/full74/plrlogprivacy.py'))['Filter']
check=runpy.run_path(str(root/'tools/check-plr-run.py'))['radio_metadata']
build=b'PLR radio worker_bytes=158008 auto_start=0'
line=b'PLR radio v2 sample=1 auth=0 ready=0 port_errno=50'
ok=build+b'\n'+line+b'\n'
bad=[line+b' extra',line[:-2]+b'300',line[:-8],build+b' payload',build[:-1]+b'1',b'PLR radio '+b'x'*4096]
for wrong in bad:
    stream=ok+wrong+b'\n' + b'private tail\n'+ok
    for split in range(len(stream)+1):
        f=filter_type()
        result=f.push(stream[:split])+f.push(stream[split:])
        assert result.startswith(ok) and result.endswith(ok) and len(result)==len(stream)
        assert b'private tail' not in result and wrong not in result[len(ok):-len(ok)]
report=check((ok+ok+line.replace(b'1 auth=0 ready=0',b'2 auth=0 ready=1')+b'\n').decode())
assert report['rejected']==3 and report['worker_bytes']==158008
assert report['observations']==[dict(sample=1,auth_receipt=False,owner_ready=False,port_errno=50)]
assert report['hardware_acceptance']=='unverified'
print('PASS R59 radio metadata, arbitrary splits, duplicates, truncation, continuation and overlong input')
