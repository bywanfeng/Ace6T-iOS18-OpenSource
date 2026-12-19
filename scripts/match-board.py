"""Compare Qualcomm's hardware identity fields on the top-level DTBO and live /."""
import os,json,hashlib,subprocess
from pathlib import Path as P
os.chdir(P(__file__).resolve().parents[1])
a=json.load(open('reports/boardcheck.json'))
tool=P('work/dtc-1.8.1')
def data(f,k,s):
 r=subprocess.check_output([tool/'fdtget','-t',('s' if s else 'x'),f,'/',k],env=dict(os.environ,DYLD_LIBRARY_PATH=str((tool/'libfdt').resolve())),text=True).strip()
 return r if s else [int(x,16) for x in r.split()]
fields={'model':'model','soc':'qcom,msm-id','board':'qcom,board-id'}
overlays={}
for f in sorted(P('work/trees').glob('overlay-*.dtbo')):
 d={k:data(f,p,k=='model') for k,p in fields.items()}
 d['match']=all(d[k]==a['live'][k] for k in fields)
 overlays[f.name]=d
sel=overlays['overlay-0.dtbo']
assert sel['match'] and a['selected']==[4,0] and not a['port_vs_live_diffs'] and set(a['live_vs_reconstructed_diffs'])==set(fields)
out={'overlay_identities':overlays,'selected_overlay':'overlay-0.dtbo','live_matches_identity':True,'checked_port_fields':list(a['port']),'port_fields_match':True,'scope':'fdtoverlay only applies fragments. Compare top-level identity against original DTBO separately. No numeric field patched.'}
P('reports/identity-check.json').write_text(json.dumps(out,indent=2)+'\n')
print([(k,v['match']) for k,v in overlays.items()])
