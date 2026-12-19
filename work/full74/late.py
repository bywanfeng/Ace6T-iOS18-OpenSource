"""Continue the *same* boot session. No adb reboot, fastboot or new image."""
import time,serve
import bootlog
from selected import connected,OUT,now,call,json,sha,NONCE,read,INFO
sub=read(OUT/'submitted.json')
assert sub['requested_nonce']==NONCE and sub['image']==INFO['image_sha256']
assert any(k=='temporary_boot' and v['rc']==0 for _,k,v in read(OUT/sub['log'])['events'])
def note(k,v):
    bootlog.note(OUT,k,v)
    with (OUT/'late.jsonl').open('a') as f:f.write(json.dumps([now(),k,v])+'\n')
    print(k,v,flush=True)
def returned():
    try:return sha((NONCE+connected()).encode())==sub['device_identity']
    except RuntimeError:return False
note('extended_listen',dict(nonce=NONCE,seconds=600))
try:serve.listen(serve.plan(),note,returned,600)
except Exception as exc:note('stop',str(exc)[:155])
