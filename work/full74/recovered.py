"""Read back the original system after a physical restart."""
from roundtrip import *
from selected import BASE
import portlog
# A new image can finish compiling while the user unlocks ColorOS. Keep
# that confirmation tied to the already recovered boot, never to pending.
previous=sys.argv[1:]
if previous==[NONCE]:previous=[]
if previous:
    if len(previous)!=1 or not re.fullmatch('[a-f0-9]{16}',previous[0]):
        raise SystemExit('recovered.py [previous-boot-id]')
    NONCE=previous[0]
    OUT=BASE/'out'/NONCE
    info=read(OUT/'boot.json')
    assert info['nonce']==NONCE
    SHA=info['image_sha256']
sub=read(OUT/'submitted.json')
if sub.get('mode')=='boot-and-serve':raise SystemExit('No automatic recovery checks for boot-and-serve')
log=OUT/sub['log']
state=read(log)
assert state['image']==sub['image']==SHA and state['requested_nonce']==sub['requested_nonce']==NONCE
def note(k,v):
    bootlog.note(OUT,k,v)
    state['events'].append([now(),k,v])
    tmp=log.with_suffix('.tmp')
    tmp.write_text(json.dumps(state,indent=2)+'\n')
    tmp.replace(log)
    print(k,v,flush=True)
phone=Handset(connected())
assert sha((NONCE+phone.serial).encode())==state['device_identity']
for _ in range(80):
    if phone.prop('sys.boot_completed')=='1':break
    time.sleep(1)
if any(k=='android_confirmed' and v for _,k,v in state['events']):
    assert state['boot_after']==phone.boot() and phone.system()==TARGET
elif not previous:recovery(phone,state,note)
else:raise SystemExit('full Android recovery must already be confirmed for a previous boot')
portlog.finish(OUT,state,note)
