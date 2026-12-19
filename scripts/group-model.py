"""Make just the relative offsets of the host simulation. Not boot metadata."""
from pathlib import Path as P
import json, os
os.chdir(P(__file__).resolve().parents[1])
def load(n):return json.loads(P('reports/'+n+'.json').read_text())
cap=load('placement-compact')
assert not cap['hardware_ready'] and not cap['conventional_memory_confirmed']
layout=cap['with_4m_buffer']
assert layout['result']=='fits model' and layout['model_window_offset']==16384
plan=load('ram-segments-compact')
assert [p['volume'] for p in plan]==['SystemOS','OS']
entries=[('Data.seed',cap['seed_bytes'])]
for p in plan:
 parts=p['pieces']+[p['index'],p['proof']]
 for idx in [len(parts)-2,len(parts)-1,*range(len(parts)-2)]:
  entries.append((p['volume']+'-'+str(idx),parts[idx]['n']))
entries.extend([('Data.table',4<<20),('Data.pool.0',256<<20)])
extents={v['name']:v for v in layout['relative_extents']}
assert len(entries)==40 and len(extents)==layout['count']==41 and extents.pop('second.buffer')['bytes']==4<<20
xs=[]
for name,n in entries:
 v=extents.pop(name);sz=(n+16383)&~16383
 assert v['bytes']==sz and v['offset']%16384==0 and v['offset']+sz<=cap['limited_to']
 xs.append('{%dULL,%dULL}'%(v['offset'],sz))
assert not extents
P('builds/volumes/Relative.inc').write_text('constexpr Interval modelWindow={16384ULL,4294967296ULL};\nconstexpr Interval model[]={\n'+',\n'.join(xs)+'\n};\n')
