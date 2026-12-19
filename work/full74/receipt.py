"""Archive both journals for one accepted PLR18END. No USB, no writes to phone."""
from selected import *
from serve import HEAD,TOTAL,LIMIT,plan
from collections import defaultdict
wire=(OUT/'usb-transfer.jsonl').read_bytes()
by=defaultdict(list)
for l in wire.splitlines():
 e=json.loads(l)
 by[e['event']].append(e)
sub=read(OUT/'submitted.json')
assert sub['requested_nonce']==by['wait_receiver'][0]['nonce']==NONCE and sub['image']==SHA
last,=by['closed'];end,=by['end_receipt']
assert not last['error'] and last['sent']==last['device_bytes']==TOTAL
assert bytes.fromhex(end['raw'])==HEAD.pack(b'PLR18END',38,8262,TOTAL,0,bytes(32))
assert len(by['request'])==len(by['tx_start'])==len(by['tx_return'])==len(by['device_rx'])==8262
assert [r['id'] for r in by['stage']]==[1,17,2,3,4,65,5] and all(not r['status'] for r in by['stage'])
i=t=0
segments=[]
for r in plan():
 n=r['n'];h=r['sha256'];slot=r['slot'];count=0
 for off in range(0,n,LIMIT):
  q,b,w,a=(by[k][i] for k in ['request','tx_start','tx_return','device_rx'])
  size=min(n-off,LIMIT)
  assert (q['slot'],q['offset'],q['size'],q['total'],q['sha256'])==(slot,off,size,n,h)
  t+=size;i+=1;count+=1
  assert b['block']==w['block']==a['blocks']==i and b['size']==w['size']==size and a['bytes']==t
 segments.append(dict(slot=slot,blocks=count,bytes=n,sha256=h))
assert t==TOTAL and i==8262
s=dict(boot_id=NONCE,image_sha256=SHA,wire_sha256=sha(wire),connection=by['receiver'],trace=by['trace_extent'],stages=by['stage'],setup=[r for r in by['device_event'] if r['kind']=='setup'],usb_sid=[hex(r['pc']) for r in by['dxe'] if r['code'] in (69,70,71)],last=last,receipt=end,duration_s=(end['elapsed_ns']-by['request'][0]['elapsed_ns'])/1e9,segments=segments,scope='Phone requests, Mac writes, per-block phone replies and final PLR18END. No boot stage after USB is asserted.')
write_new(OUT/'transfer-summary.json',s)
print('USB',NONCE,len(segments),i,t,s['duration_s'],s['usb_sid'])
