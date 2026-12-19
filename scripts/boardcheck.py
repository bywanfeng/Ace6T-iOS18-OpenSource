"""Reconstruct the selected board DT offline and compare it with live and port descriptions."""
import re,struct,os,subprocess,json,hashlib
from pathlib import Path as P
os.chdir(P(__file__).resolve().parents[1])
out=P('work/trees');out.mkdir(exist_ok=True)
tool=P('work/dtc-1.8.1');env=dict(os.environ,DYLD_LIBRARY_PATH=str((tool/'libfdt').resolve()))
def get(f,node,prop,s=False):
 r=subprocess.check_output([tool/'fdtget','-t','s' if s else 'x',f,node,prop],env=env,text=True).strip()
 return r if s else [int(x,16) for x in r.split()]
def store(f,data):
 assert len(data)>=40 and struct.unpack('>II',data[:8])==(0xd00dfeed,len(data))
 (out/f).write_bytes(data)
b=P('work/unpacked/vendor_boot/dtb').read_bytes()
i=0
while b:
 magic,size=struct.unpack_from('>II',b)
 assert 40<=size<=len(b)
 store(f'base-{i}.dtb',b[:size]);i+=1;b=b[size:]
d=P('device/images/dtbo_a.img').read_bytes()
magic,total,header,stride,n,offset,page,version=struct.unpack_from('>8I',d)
assert magic==0xd7b7ab1e and version==0 and total<=len(d) and stride>=32 and offset+n*stride<=total
for k in range(n):
 l,a=struct.unpack_from('>II',d,offset+stride*k)
 assert a+l<=total
 store(f'overlay-{k}.dtbo',d[a:a+l])
ci=P('device/components.txt').read_text()
idx,ov=[int(re.search('androidboot.'+k+'_idx = "(\\d+)"',ci)[1]) for k in ('dtb','dtbo')]
selected=out/'selected.dtb'
subprocess.run([tool/'fdtoverlay','-i',out/f'base-{idx}.dtb','-o',selected,out/f'overlay-{ov}.dtbo'],env=env,check=True)
live=P('device/live.dtb');archive=P('builds/ace6t-archive.dtb');soc='/soc/'
spi=soc+'qcom,qupv3_1_geni_se@ac0000/spi@a90000';hbp=spi+'/hbp_spi@0';touch=soc+'synaptics@0';gic=soc+'interrupt-controller@17000000';ufs=soc+'ufshc@1d84000'
def vals(f):
 return {'model':get(f,'/','model',True),'soc':get(f,'/','qcom,msm-id'),'board':get(f,'/','qcom,board-id'),'cpus':[get(f,'/cpus/cpu@'+a,'reg') for a in ['0','100','200','300','400','500','10000','10100']],
 'gic':get(f,gic,'reg'),'redistributor_stride':get(f,gic,'redistributor-stride')[-1],'ufs':get(f,ufs,'reg')[:4],
 'spi':get(f,spi,'reg'),'spi_interrupt':get(f,spi,'interrupts'),'hbp':get(f,hbp,'status',True),'hbp_link':get(f,hbp,'phandle')==get(f,touch,'device,attached_bus'),
 'hz':get(f,hbp,'spi-max-frequency')[0],'mode':get(f,hbp,'bus,spi-mode')[0],
 'touch':get(f,touch,'device,chip_name',True),'touch_enable':get(f,touch,'status',True),'irq':get(f,touch,'interrupts')[0],
 'resolution':get(f,touch,'device,resolution')}
x=vals(live);y=vals(selected)
port={'cpus':[get(archive,'/cpus/cpu@'+a,'reg') for a in ['0','100','200','300','400','500','10000','10100']],
 'gic':get(archive,'/intc@17000000','reg'),'redistributor_stride':get(archive,'/intc@17000000','redistributor-stride')[-1],'ufs':get(archive,'/ufshc@1d84000','reg'),'spi':get(archive,'/spi@a90000','reg')[1::2],'spi_interrupt':get(archive,'/spi@a90000','interrupts')}
for key,prop in [('hz','spi-max-frequency'),('mode','spi-mode'),('irq','unixnu,touch-irq-line'),('resolution','touch-resolution'),('touch','chip-name')]:
 z=get(archive,'/spi@a90000/touch@0',prop,key=='touch');port[key]=z if key in ('resolution','touch') else z[0]
reg=get(live,'/memory','reg')
ranges=sorted([(a<<32|b,(a<<32|b)+(c<<32|d)) for a,b,c,d in zip(*[iter(reg)]*4) if c or d])
ram=[(int(a,16),int(b,16)+1) for a,b in re.findall('^([0-9a-f]+)-([0-9a-f]+) : System RAM$',P('device/iomem.txt').read_text(),re.M)]
high=max(ram,key=lambda r:r[1]-r[0])
result={'base_count':i,'overlay_count':n,'selected':[idx,ov],'selected_sha256':hashlib.sha256(selected.read_bytes()).hexdigest(),'live':x,'reconstructed':y,'port':port,'live_vs_reconstructed_diffs':[k for k in x if x[k]!=y[k]],'port_vs_live_diffs':[k for k in port if port[k]!=x[k]],'high_DT_ranges':[[hex(a),hex(b)] for a,b in ranges if a>=0x8c0000000],'android_largest_region':[hex(a) for a in high],'bytes':high[1]-high[0],'splash':get(live,'/reserved-memory/splash_region','reg')}
P('reports/boardcheck.json').write_text(json.dumps(result,indent=2)+'\n')
print({k:v for k,v in result.items() if k not in ['port','live','reconstructed']})
