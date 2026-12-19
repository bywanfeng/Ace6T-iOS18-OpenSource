"""Optional read-only feature check over a specifically selected, existing authorized transport."""
from pathlib import Path as P
import subprocess as s,os,json,re,sys
os.chdir(P(__file__).resolve().parents[1])
if not __debug__:raise SystemExit('assertions required')
target=sys.argv[1]
assert re.fullmatch(r'192\.168\.10\.[0-9]+:[0-9]+',target)
def device(*args):
 return s.check_output([str(P.home()/'Library/Android/sdk/platform-tools/adb'),'-s',target,'shell',*args],text=True,env={**os.environ,'ADB_LIBUSB':'1'},timeout=12).strip()
assert device('getprop','ro.product.model')=='PLR110'
assert device('getprop','ro.build.display.id')=='PLR110_17.0.1.200(CN01)'
lines=device('grep', '-E', "'^(Features|CPU implementer|CPU architecture|CPU part|processor)'",'/proc/cpuinfo').splitlines()
cores=[]
for row in lines:
 k,v=map(str.strip,row.split(':',1))
 if k=='processor':cores.append({'index':int(v)})
 elif k=='Features':cores[-1]['features']=v.split()
 elif k in ('CPU implementer','CPU architecture','CPU part'):cores[-1][k]=v
assert len(cores)==8
common=set.intersection(*(set(c['features']) for c in cores))
r=dict(source='PLR110 ColorOS C.11 Android Linux CPU feature strings. No inference of EL1 availability.',cores=cores,common=sorted(common))
P('reports/cpu.json').write_text(json.dumps(r,indent=2)+'\n')
print('common',sorted(common));print([(c.get('CPU implementer'),c.get('CPU part')) for c in cores])
