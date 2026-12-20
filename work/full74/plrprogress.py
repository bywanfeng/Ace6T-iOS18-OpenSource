# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Bounded, streaming PLR observations. Read only complete outer records.

A snapshot answers what the receiver has seen so far. It cannot attest panel
output, modem activity, attachment to a network or physical SIM presence.
"""
from collections import Counter
import re
import bootresult
import plrlogprivacy as wire
from plrtrap import TrapObserver
import plrspace

PROCESSES=(b'SpringBoard',b'backboardd',b'CommCenter',b'Preferences',b'cameracaptured',
           b'iconservicesagent',b'wifid',b'audiomxd',b'Measure',b'Camera')
_PROCESS=b'('+b'|'.join(PROCESSES)+b')'
_EXEC=re.compile(rb'PLR exec [0-9]{1,10} '+_PROCESS)
_EXIT=re.compile(rb'PLR exit request [0-9]{1,10} '+_PROCESS+rb' wait-status=([0-9a-f]{1,8})')
_STATUS=re.compile(rb'FXLOG (?:[0-9]{10}|\[redacted\])\.000 ace6t-wifi-dhcp\[[1-9][0-9]{0,5}\] '
                   rb'station=(none|en[0-9]{1,2}) config=(-?[0-9]{1,4}) link=(-1|[01]) ipv4=(-1|[01]) lease=(-1|[01])')
_SCAN=re.compile(rb'Ace6t Wi-Fi scan count=([0-9]{1,4}) status=(-?[0-9]{1,5})')
# Exact outer records only. A station address is not an internet verdict.
# Do not join an unversioned DHCP/helper observation to another association.
_JOIN=re.compile(rb'Ace6t Wi-Fi: association request len=\d+ generation=(\d+) ssidBytes=\d+ keyBytes=\d+ cipher=\d+ status=(-?\d+)')
_UP=re.compile(rb'Ace6t Wi-Fi(?:: link up generation=(\d+) frequency=\d+ rssi=-?\d+ snr=-?\d+| station linked generation=(\d+) frequency=\d+)')
_ADDR=re.compile(rb'Ace6t Wi-Fi: BSD IPv4 ready generation=(\d+) dhcpTrace=([0-9a-f]{1,8})')
_RADIO_CHANGE=re.compile(rb'Ace6t Wi-Fi: radio power=([01]) generation=(\d+)')
_STOP=re.compile(rb'PLR wlanstop v1 on=[01] joining=[01] linked=[01]')
_HELPER_EXIT=re.compile(rb'PLR exit request \d+ ace6t-wifi-dhcp wait-status=[0-9a-f]+')
_METRICS={
  'path':'gen n dora addr router mask dns arp/ matched/ dns53/ replies',
  'ip':'gen n ip4/ ip6/ offnet/ tcp/ udp443/ reject/ mask#',
  'flow':'gen n dns_ok dns_trunc dns_error syn synack bidir port443 evict',
  'ring':'gen n pending moved completed invalid duplicate rxretry',
  'layout':'gen n excluded raw frag drop chains pieces short pending#',
  'renew':'ms issue rc!',
  'adomain':'state slots banks free idle rpc pcm owner',
  'adspctl':'state modules rpc rpc_tx rx_calls amdb amdb_tx rpc_error amdb_error playback',
  'atfa':'chip read revision# control# flags0# flags1# manager# flags3#',
  'route':'ms setup? primary? router? dns? route+',
  'q':'depth accepted hold resume stale advisory_or_error rxerr',
  'survey':'linked mask# directed bursts elapsed_ms status!',
  'cache':'served mask#',
  'areserve':'present raw final flags bound disjoint outside assign dma',
  'aprotect':'muted profile vi_live play',
  'aintent':'state asked ack commands staged rpc_data graph_sent play',
}
def radio_metric(line):
    for key,spec in _METRICS.items():
        prefix=('PLR '+('' if key.startswith('a') else 'wlan')+key+' v1 ').encode()
        if not line.startswith(prefix): continue
        tokens=line[len(prefix):].split(b' ')
        fields=spec.split()
        if key=='route' and len(tokens)==len(fields)+1:
            fields.append('apply!')
        if len(fields)!=len(tokens): return None
        out={}
        for field,item in zip(fields,tokens):
            name=field.rstrip('/#?!+')
            k,sep,v=item.partition(b'=')
            if not sep or k!=name.encode(): return None
            pattern={'/':rb'\d{1,10}/\d{1,10}','#':rb'[0-9a-f]{1,8}','?':rb'-1|0|1',
                     '+':rb'-1|[0-3]', '!':rb'-?\d{1,10}'}.get(field[-1],rb'\d{1,20}')
            if not re.fullmatch(pattern,v): return None
            parsed=list(map(int,v.split(b'/'))) if field.endswith('/') else int(v,16 if field.endswith('#') else 10)
            if isinstance(parsed,list):
                if any(x>0xffffffff for x in parsed): return None
            elif name=='apply':
                if not -1<=parsed<=0x7fffffff: return None
            elif field.endswith('!'):
                if not -(1<<31)<=parsed<1<<31: return None
            elif parsed>(0xffffffffffffffff if name=='ms' else 0xffffffff):
                return None
            out[name]=parsed
        if key=='renew' and not 1<=out['issue']<=3: return None
        if key=='atfa' and (out['chip']>1 or out['read']>1): return None
        return key,out

_HEADER=rb' sample=([0-9]{1,2})(?: elapsed_s=([0-9]{1,6}) changed=([01]))? '
_MPSS=re.compile(rb'PLR MPSS v([12])'+_HEADER+rb'result=([0-9]{1,2}) items=([0-9]{1,2}) state=([0-9]{1,3}) restart=([01])')
_RADIO=re.compile(rb'PLR radio v([23])'+_HEADER+rb'auth=([01]) ready=([01]) port_errno=([0-9]{1,3})')
_RESULT=('valid','bad_window','bad_table','no_partition','bad_partition','bad_list',
         'no_inbound','bad_inbound','no_kernel_entry','changed','cached_not_scanned')
_DISK3=re.compile(rb'(obj_checksum_verify|obj_read|obj_write_prepare|tx_flush_thread|nx_corruption_detected_int|'
                  rb'fs_tx_enter_internal|fs_map_file_offset_ext|prepare_write_and_lock|'
                  rb'apfs_find_gaps_middle_out):[0-9]+: disk3(?:s1)? ')
_EILSEQ=re.compile(rb'\b(?:err(?:or)?|errno)[ =:]+92\b|\bIllegal byte sequence\(92\)|'
                   rb'\berror (?:setting mapping for write|deleting old mapping) 92\b|\btx_flush\(\d+\) failed, 92,',re.I)
_FULL=re.compile(rb'\bENOSPC\b|\bNo space left on device\(28\)|\b(?:err(?:or)?|errno)[ =:]+28\b|'
                 rb'\berror (?:setting mapping for write|deleting old mapping) 28\b|\btx_flush\(\d+\) failed, 28,',re.I)
_CHECKSUM=re.compile(rb'obj_checksum_verify:[0-9]{1,6}: disk3s1 failed: cksum ')
_TX=re.compile(rb'tx_flush_thread:[0-9]{1,6}: disk3 tx_flush\([0-9]{1,12}\) failed, 92,')
_BLOCK=re.compile(rb'obj_read:[0-9]{1,6}: disk3s1 [^\r\n]{1,155} paddr 0x([a-f0-9]{1,16}) error verifying checksum')
_COUNTERS={'PLR wlan v2':'requests','PLR wlan v3':'copyout','PLR dhcpparent v1':'dhcp_parent',
           'PLR ifname v1':'interface_namer'}
_BINS=('lt17','lt34','lt50','lt100','lt500','lt1000','lt5000','ge5000')
_HEAP=('no_map','no_property','bad_encoding','zero_address','bad_size','unaligned','outside_dma32','valid_shape')
_RPC=('not_requested','ineligible','no_slot','broken','timeout','channel_up','apm_failed','pending')


class DeviceProgress:
    def __init__(self):
        self.starts=Counter()
        self.traps=TrapObserver()
        self.exits=Counter()
        self.signals=Counter()
        self.battery={}
        self.battery_errors=0
        self.wifi={}
        self.audio={}
        self.audio_transport={}
        self.apm_detail=None
        self.disk={}
        self.space=plrspace.SpaceMonitor()
        self.ram_latest={}
        self.ram_peak=Counter()
        self.ram_samples=Counter()
        self.watch_gaps=Counter()
        self.watch_missed=0
        self.io_errors=Counter()
        self.first_fault={}
        self.apfs=Counter()
        self.blocks=set()
        self.block_limit=False
        self.gpu={}
        self.gap={}
        self.present=None
        self.mpss=self.radio=None
        self.peers=None
        self.peer_samples=0
        self.peer_changes=Counter()
        self.map_header=None
        self.windows={}
        self.map_rejected=False
        self.samples=Counter()
        self.results=Counter()
        self.late=0
        self.post_exec=0
        self.last_valid=None
        self.issues=Counter()

    def modem(self,line):
        radio=line.startswith(b'PLR radio ')
        m=(_RADIO if radio else _MPSS).fullmatch(line)
        if not m: return
        version,n,age,changed=(int(s) if s is not None else None for s in m.groups()[:4])
        later=age is not None
        if later!=(n>=10) or n>98 or (later and age>604800) or version!=1+int(radio)+int(later):
            self.issues['modem_header']+=1
            return
        row=dict(sample=n,elapsed_s=age,changed=changed)
        if radio:
            auth,ready,error=map(int,m.groups()[4:])
            if ready>auth or error>255 or not (ready or error):
                self.issues['radio_values']+=1
                return
            row.update(auth=auth,ready=ready,port_errno=error)
            self.radio=row
            self.samples['radio']+=1
            return
        result,items,state,restart=map(int,m.groups()[4:])
        if (result>=len(_RESULT) or items>31 or state & ~0x8f or
            (not result and not items & 2) or (result and (state or restart))):
            self.issues['smem_values']+=1
            return
        row.update(result=result,description=_RESULT[result],items=items,
                   state=state if not result else None,restart_bit=restart if not result else None)
        if not result:
            row.update(fatal=bool(state&1),ready_bit=bool(state&2),handover=bool(state&4),
                       stop_ack=bool(state&8),shutdown_ack=bool(state&128))
            self.last_valid=row
        self.samples['mpss']+=1
        self.late+=int(later)
        self.post_exec+=int(self.starts['CommCenter']>0)
        self.results[_RESULT[result]]+=1
        self.mpss=row

    def memory(self,line):
        if line==b'PLR ramwatch unavailable':
            self.watch_gaps['unavailable']+=1
            return
        metric=wire.ui_metric(line)
        if not metric:
            self.issues['ram_values']+=1
            return
        kind,v=metric
        key=kind.split()[1]
        self.ram_samples[key]+=1
        if key=='ramwatch':
            last=self.ram_latest.get(key)
            if last:
                if v['n']<=last['n'] or v['us']<last['us']:
                    self.watch_gaps['counter_or_time_regression']+=1
                    return
                elif v['us']-last['us']>90000000: self.watch_gaps['late_intervals']+=1
            missing=v['n']-(last['n'] if last else 0)-1
            if missing>0:
                self.watch_gaps['sequence_missing']+=missing
                self.watch_missed=0
            self.watch_missed=0 if v['ok'] else self.watch_missed+1
            if not v['ok']: self.watch_gaps['busy_or_offline']+=1
            else: self.ram_latest['last_good_watch']=v
        self.ram_latest[key]=v
        if key=='ramdisk':
            self.disk=v
            if v['cause']>=3: self.io_errors['cause.'+str(v['cause'])]+=1
        if key=='ramio' and v['rc']: self.io_errors['io.'+str(v['rc'])]+=1
        if v.get('ok',1):
            for k in ('usedKiB','poolKiB','freePages','trim','reclaimed','zero','full','alloc','short',
                      'idleKiB','pendingKiB','returnedKiB','splitTrim','splitZero'):
                if k in v: self.ram_peak[k]=max(self.ram_peak[k],v[k])

    def network(self,line):
        w=self.wifi
        if _HELPER_EXIT.fullmatch(line):
            w.pop('station',None)
            w.pop('route',None)
            w.pop('renew',None)
            w['helper_exits']=w.get('helper_exits',0)+1
            return
        def invalidate():
            for key in ('association','station','route','renew','flow','ring','layout','path','ip','dhcp_phase','last_apply'):
                w.pop(key,None)
        if m:=_RADIO_CHANGE.fullmatch(line):
            invalidate()
            w['radio_on']=int(m[1])
            w['generation_boundary']=int(m[2])
        elif _STOP.fullmatch(line):
            invalidate()
            w['radio_on']=0
        elif m:=_JOIN.fullmatch(line):
            if int(m[2])==0:
                gen=int(m[1])
                prev=w.get('association',{}).get('gen',w.get('generation_boundary'))
                if prev is not None and ((gen-prev)&0xffffffff)>=1<<31:
                    w['unmatched']=w.get('unmatched',0)+1
                    return
                if w.get('association',{}).get('gen')==gen: return
                invalidate()
                w['association']={'gen':int(m[1])}
            else: w['last_request_error']=int(m[2])
        elif m:=_UP.fullmatch(line):
            gen=int(m[1] or m[2])
            boundary=w.get('generation_boundary')
            if (w.get('radio_on')==0 or w.get('association',{}).get('gen',gen)!=gen or
                    (boundary is not None and ((gen-boundary)&0xffffffff) >= 1<<31)):
                w['unmatched']=w.get('unmatched',0)+1
                return
            w.setdefault('association',{'gen':gen})['linked']=True
        elif m:=_ADDR.fullmatch(line):
            current=w.get('association',{})
            if current.get('gen')==int(m[1]) and current.get('linked'):
                current.update(bsd_ipv4=True,dhcp_trace=int(m[2],16))
            else: w['unmatched']=w.get('unmatched',0)+1
        elif m:=re.fullmatch(rb'Ace6t Wi-Fi DHCP phase=([a-f0-9]{1,8})',line):
            w['dhcp_phase']=int(m[1],16)
        elif m:=_SCAN.fullmatch(line):
            w['scan']=dict(count=int(m[1]),status=int(m[2]))
        elif row:=radio_metric(line):
            kind,v=row
            if kind=='atfa':
                self.audio_transport.setdefault(kind,{})[str(v['chip'])]=v
            elif kind.startswith('a'):
                self.audio_transport[kind]=v
            elif kind in ('path','ip','flow','ring','layout') and (w.get('association',{}).get('gen')!=v['gen'] or
                    w.get(kind,{}).get('n',0)>v['n']):
                w['unmatched']=w.get('unmatched',0)+1
            else:
                if kind=='route' and v.get('apply',-1)>=0:
                    w['last_apply']=dict(ms=v['ms'],rc=v['apply'])
                w[kind]=v

    def feed(self,line):
        self.traps.feed(line)
        if line.startswith(plrspace.PREFIX):
            self.space.feed(line)
            return
        if len(line)>512: return
        if line.startswith(b'FXLOG '):
            if m:=_STATUS.fullmatch(line):
                self.wifi['station']=dict(interface=m[1].decode(),config=int(m[2]),link=int(m[3]),
                                          ipv4=int(m[4]),lease=int(m[5]))
            return
        if line.startswith((b'Ace6t Wi-Fi ',b'Ace6t Wi-Fi: ',b'PLR wlan',b'PLR areserve ',b'PLR aprotect ',b'PLR aintent ',b'PLR adomain ',
                             b'PLR adspctl ',b'PLR atfa ',b'PLR exit request ')):
            self.network(line)
        if not line.startswith(b'PLR '):
            if _DISK3.match(line):
                if _EILSEQ.search(line):
                    self.apfs['explicit_errno92']+=1
                    self.space.note('errno92')
                if _FULL.search(line):
                    self.apfs['explicit_enospc']+=1
                    self.space.note('enospc')
            if _CHECKSUM.match(line):
                self.apfs['checksum_lines']+=1
                self.space.note('checksum')
            elif _TX.match(line): self.apfs['flush_errno92_lines']+=1
            elif line.startswith(b'apfs_find_gaps_middle_out:') and b'disk3s1 Unexpected allocated/unwritten range' in line:
                self.apfs['sparse_warnings']+=1
            elif m:=_BLOCK.fullmatch(line):
                b=int(m[1],16)
                if len(self.blocks)<64: self.blocks.add(b)
                elif b not in self.blocks: self.block_limit=True
            return
        if line.startswith((b'PLR radio v',b'PLR MPSS v')):
            self.modem(line)
        elif line.startswith(b'PLR peers '):
            metric=wire.ui_metric(line)
            if not metric:
                self.issues['smem_peers']+=1
                return
            v=metric[1]
            if self.peers:
                for name,mask in (('adsp','aitems'),('wpss','witems')):
                    if (v[name],v[mask])!=(self.peers[name],self.peers[mask]):
                        self.peer_changes[name]+=1
            self.peers=v
            self.peer_samples+=1
        elif line.startswith((b'PLR rmap ',b'PLR rspan ')):
            header=line.startswith(b'PLR rmap ')
            if header:
                self.map_header=None
                self.windows={}
                self.map_rejected=False
            metric=wire.ui_metric(line)
            if metric:
                row=metric[1]
                if header:
                    self.map_header=row
                    return
                name=wire.RADIO_SPANS[row['id']]
                if self.map_header and self.map_header['valid'] and name not in self.windows:
                    self.windows[name]=row
                    return
            self.issues['loader_map']+=1
            self.map_rejected=True
        elif m:=_EXEC.fullmatch(line):
            self.starts[m[1].decode()]+=1
            if m[1]==b'SpringBoard': self.space.note('sb_exec')
        elif m:=_EXIT.fullmatch(line):
            name=m[1].decode()
            self.exits[name]+=1
            code=int(m[2],16)&0x7f
            if name=='SpringBoard': self.space.note('sb_exit',wait_status=int(m[2],16))
            if 0<code<32: self.signals[name+'.'+str(code)]+=1
        elif line.startswith(b'PLR battery '):
            if line.startswith(b'PLR battery read failed '):
                self.battery_errors+=1
                self.battery['last_read_failed']=True
            elif m:=bootresult.GAUGE.match(line+b'\n'):
                self.battery.update(sample=int(m[1]),soc=int(m[2]),mv=int(m[3]),ma=int(m[4]),
                                    last_read_failed=False)
        elif line.startswith((b'PLR ramdisk ',b'PLR data T',b'PLR ramwatch ',b'PLR ramslab ',b'PLR ramio ',b'PLR rampack ')):
            self.memory(line)
        elif line.startswith((b'PLR apm ',b'PLR audio ',b'PLR wlan ',b'PLR gpu ',b'PLR present ',b'PLR gapstat ',
                              b'PLR ramfirst ',b'PLR ifname ',b'PLR dhcpparent ')):
            parsed=wire.ui_metric(line)
            if not parsed: return
            kind,v=parsed
            if kind in _COUNTERS:
                self.wifi[_COUNTERS[kind]]=v
            elif kind=='PLR apm v1':
                self.apm_detail=v
            elif kind=='PLR audio v1':
                if v['phase']==2:
                    detail=self.apm_detail
                    if detail is not None: v=dict(v,apm_detail=detail)
                    v=dict(v,was_late=bool(v['wait_ms']>3000 or (detail and detail['late'])),
                           short_budget=(v['rpc']==4 and v['wait_ms']<3000))
                self.apm_detail=None
                self.audio=dict(v,heap_status=_HEAP[v['heap']],rpc_status=_RPC[v['rpc']],
                                playback='unverified')
            elif kind=='PLR ramfirst v1':
                self.first_fault.setdefault(str(v['cause']),v)
            elif kind=='PLR gpu v1' and v['stage'] in (3,4):
                self.gpu[str(v['role'])+('.submit' if v['stage']==3 else '.fence')]=v
            elif kind=='PLR present v1':
                self.present=v
            elif kind=='PLR gapstat v1':
                if sum(v[key] for key in _BINS)!=v['total']:
                    self.issues['gap_totals']+=1
                    return
                self.gap[('idle','input','motion')[v['kind']]]=v

    def report(self,device_us=0):
        paired=bool(self.radio and self.mpss and all(
            self.radio[k]==self.mpss[k] for k in ('sample','elapsed_s','changed')))
        missing=[name for name in wire.RADIO_SPANS if name not in self.windows]
        complete=bool(self.map_header and self.map_header['valid'] and not missing and not self.map_rejected)
        loader=dict(header=self.map_header,windows=dict(self.windows),missing=missing,records_complete=complete,
                    incomplete_or_crossed=[name for name,row in self.windows.items() if not row['covered']],
                    ownership='unverified')
        peers=dict(samples=self.peer_samples,changes=dict(self.peer_changes),latest=self.peers,
                   matched_latest=bool(paired and self.peers and not self.peers['ref'] and
                                       self.peers['sample']==self.mpss['sample']))
        return dict(starts=dict(self.starts),exits=dict(self.exits),exit_signals=dict(self.signals),
                    springboard_traps=self.traps.report(),
                    battery=dict(self.battery,read_error_lines=self.battery_errors),wifi=dict(self.wifi),
                    audio=dict(self.audio,**self.audio_transport),
                    radio=dict(samples=dict(self.samples),latest_radio=self.radio,latest_smem=self.mpss,
                               matched_latest=paired,late_samples=self.late,after_commcenter_exec=self.post_exec,
                               outcomes=dict(self.results),last_valid_smem=self.last_valid,
                               communication='unverified',loader_map=loader,peers=peers),
                    data_space=self.space.report(device_us),
                    ram=dict(last=self.disk,first_faults=dict(self.first_fault),apfs=dict(self.apfs),
                             backing=plrspace.backing(self.ram_latest.get('ramwatch'),device_us),
                             latest=dict(self.ram_latest),sample_counts=dict(self.ram_samples),
                             peak_observed=dict(self.ram_peak),failure_reports=dict(self.io_errors),
                             watch_gaps=dict(self.watch_gaps),consecutive_unavailable=self.watch_missed,
                             checksum_addresses_observed=len(self.blocks),address_count_capped=self.block_limit),
                    display=dict(last_per_client=dict(self.gpu),last_present=self.present,
                                 retirement_intervals=dict(self.gap)),rejected=dict(self.issues))
