#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Validate a single local capture, reconstruct FXUI and align diagnostic clocks.

By default emit only metrics. --extract-local additionally writes the formatted
OS messages under the matching private capture (0600, never overwrites).
"""
import argparse
import collections
import heapq
import json
import os
from pathlib import Path
import re
import runpy
import tempfile
import sys
from datetime import datetime

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'work/full74'))
import plrui
import plrspace
import plrlogprivacy as wire
session=runpy.run_path(str(ROOT/'tools/check-plr-session.py'))
Swipe=runpy.run_path(str(ROOT/'tools/check-plr-swipe.py'))['SwipeAccumulator']
ROLES=plrui.NAMES
STAGES=('library_source','library_data','compute_function','compute_descriptor',
        'render_descriptor','commit','wait_completed','wait_scheduled')
SLOTS=plrui.SLOTS
Messages=plrui.Messages
if not __debug__: raise SystemExit('assertions required')


class Diagnostics:
    def __init__(self,private=None):
        self.out=private
        self.health=plrui.Health()
        self.space=self.health.device.space
        self.space.keep_series()
        self.messages=self.health.messages
        self.swipe=Swipe()
        self.kinds=collections.Counter()
        self.totals={name:collections.Counter() for name in ROLES}
        self.last={}
        self.events=collections.deque(maxlen=2048)
        self.slowest=[]
        self.seq=0
        self.high=collections.Counter()
        self.batches={}
        self.pace={}
        self.faults={}
        self.capacity={}
        self.ram_sequence=0
        self.typed=collections.Counter()
        self.gap_clock=0
        self.heartbeat=0
        self.lcs=[]
        self.lcs_detail=[]
        self.icons=[]
        self.graphics=[]
        self.waits=[]
        self.holds=[]
        self.edge={}
        self.open_holds={}
        self.wait_drops=collections.Counter()

    def context(self,start,end,tag):
        if not 0<start<=end: return
        self.events.append((start,end,tag))
        for _,_,window in self.slowest:
            if start<=window['end_us']+500000 and end+500000>=window['input_us']:
                window['nearby'][tag]+=1

    def focus(self,v):
        if not v['kind'] or not v['age_us']: return
        start=v['input_us']
        end=plrui.gap_time_us(v)
        if end is None: return
        pending=v['kind']==3
        # A pending poll is another lower bound for the same input. Keep
        # earlier context even after the short nearby-event ring wraps.
        for i,(_,seq,row) in enumerate(self.slowest):
            if (row['input_us'],row['hid'])!=(start,v['hid']): continue
            if row['phase']!=v['phase']: return
            prior=row['end_us']
            if pending and (row['pending'] or end<=prior):
                row['pending_max_age_us']=max(row['pending_max_age_us'],end-start)
            if not row['pending'] or end<prior: return
            row['nearby'].update(tag for a,_,tag in self.events if prior+500000<a<=end+500000)
            row.update(end_us=end,input_age_us=end-start,pending=pending,frame=v['f'])
            self.slowest[i]=(end-start,seq,row)
            heapq.heapify(self.slowest)
            return
        if len(self.slowest)>=16 and end-start<=self.slowest[0][0]: return
        self.seq+=1
        nearby=collections.Counter(name for a,b,name in self.events if a<=end+500000 and b+500000>=start)
        rec=dict(input_us=start,end_us=end,input_age_us=end-start,hid=v['hid'],
                 frame=v['f'],phase=v['phase'],pending=pending,nearby=nearby,
                 pending_max_age_us=end-start if pending else 0)
        heapq.heappush(self.slowest,(end-start,self.seq,rec))
        if len(self.slowest)>16: heapq.heappop(self.slowest)

    def primary_row(self,idx,line,tick,wall=None):
        self.space.receipt(idx,tick)
        self.feed(line,tick,wall)

    def feed(self,line,rx_ns=None,wall=None):
        m=self.health.feed(line,rx_ns,wall)
        self.swipe.feed(line)
        if line.startswith(b'FXUI '):
            if m:
                label=ROLES[m['source_id']-1]
                self.totals[label][m['kind']]+=1
                if self.out:
                    for part in plrui.json_parts(m): self.out.write(part)
                    self.out.write('\n')
                if not isinstance(m['text'],str):
                    if not self.out: m['text'].close()
                    if m['kind'] in ('error','fault'):
                        self.context(m['callback_us'],m['callback_us'],label+'.error')
                    return
                metric=wire.ui_metric(m['text'].encode('utf-8','surrogateescape'))
                if metric and metric[0]=='PLR gputime v1':
                    row=metric[1]
                    label=label+'.'+STAGES[row['stage']]
                    self.high[label]=max(self.high[label],row['duration_us'])
                    self.context(row['us'],row['us']+row['duration_us'],label)
                elif m['kind'] in ('error','fault'):
                    self.context(m['callback_us'],m['callback_us'],label+'.error')
                if metric and metric[0] in wire.PROBE_KINDS+('PLR metal v1',):
                    kind,row=metric
                    if ((kind=='PLR metal v1' and m['source_id']==row['role']) or
                        (kind in wire.PROBE_KINDS and ROLES[m['source_id']-1]=='ace6t-touch-state')):
                        self.feed(m['text'].encode('ascii'))
            return
        fx_source=None
        if line.startswith(b'FXLOG '):
            h=wire._FX.match(line)
            if not h: return
            fx_source=h[1]
            line=line[h.end():]
        if not line.startswith(b'PLR '): return
        parsed=wire.ui_metric(line)
        if not parsed: return
        typ,v=parsed
        if fx_source:
            if typ in wire.PROBE_KINDS:
                if fx_source!=b'ace6t-touch-state': return
            elif typ=='PLR metal v1':
                if fx_source!=ROLES[v['role']-1].encode(): return
            else:
                return
        self.typed[typ]+=1
        if typ=='PLR pace v1':
            key=('all_adjacent','moving_at_both_ends','present','gpu_call','paired_store','validation_to_present')[v['kind']]
            prev=self.pace.get(key)
            if not prev or v['n']>prev['n']:
                self.pace[key]=dict(v,mean_us=round(v['sum_us']/v['total'],2))
        if typ=='PLR touchstat v1':
            key=('contact_packet_interval','accepted_hid_interval','read','attn_to_hid','wake_lateness')[v['kind']]
            out=self.batches.setdefault(key,dict(last_batch=0,missing=0,total=0,peak_us=0,bins=[0]*7))
            if v['n']>out['last_batch']:
                out['missing']+=v['n']-out['last_batch']-1
                out['last_batch']=v['n']
                out['peak_us']=max(out['peak_us'],v['peak_us'])
                out['total']+=v['total']
                out['bins']=[a+b for a,b in zip(out['bins'],v['bins'])]
        if typ in ('PLR uimon v1','PLR touchmark v1','PLR touchio v1','PLR joinrx v1','PLR wlanrx v1',
                   'PLR wlandaemon v1','PLR wlanstop v1','PLR wlanidle v1',
                   'PLR aroute v1','PLR acredit v1'):
            self.last[typ]=v
            if typ=='PLR touchio v1':
                for name in ('read_peak_us','dispatch_peak_us'):
                    self.high['Touch.'+name]=max(self.high['Touch.'+name],v[name])

        if typ in ('PLR data','PLR ramdisk v1','PLR ramslab v1','PLR ramwatch v1','PLR rampack v1'):
            # Preserve both endpoints of a long capture and keep the record
            # order across sources. Never invent timestamps for the T labels.
            self.ram_sequence+=1
            item=dict(order=self.ram_sequence,**v)
            self.last[typ]=v
            series=self.capacity.get(typ)
            if series is None:
                series=self.capacity[typ]=dict(first=item,tail=collections.deque(maxlen=1023))
            else: series['tail'].append(item)
        if typ=='PLR uiprio v1': self.last['priority.'+ROLES[v['src']-1]]=v
        if typ in ('PLR uistat v1','PLR uistat v2'):
            self.last['status.'+ROLES[v['src']-1]]=v
        if typ=='PLR uistream v1':
            if self.heartbeat: self.gap_clock=max(self.gap_clock,v['us']-self.heartbeat)
            self.heartbeat=v['us']
            self.last['stream']=v
        if typ=='PLR gap v1': self.focus(v)
        if typ in ('PLR gpuwait v1','PLR ramio v1'):
            tag=('GPU.'+ROLES[v['role']-1]+('.submit' if v['stage']==3 else '.fence')
                 if 'role' in v else 'Data.'+('read','write','unmap')[v['op']])
            duration=v['gate_us']+v.get('work_us',v.get('call_us',0))
            self.high[tag]=max(self.high[tag],duration)
            self.context(v['us'],v['us']+duration,tag)
        if typ=='PLR uiipc v1':
            tag='IPC.'+SLOTS[v['slot']]
            self.high[tag]=max(self.high[tag],v['peak'],v['hold'])
            if max(v['hold'],v['peak'])>=16000:
                self.context((v['ms']-v['span'])*1000,v['ms']*1000,tag)
        if typ=='PLR uilag v1':
            slot=SLOTS[v['slot']]
            self.last['scheduler.'+slot]=v
            if v['rq']>=16: self.context((v['ms']-v['span'])*1000,v['ms']*1000,slot+'.runqueue')
        if typ=='PLR uiwaitloss v1': self.wait_drops[SLOTS[v['slot']]]+=v['lost']
        if typ=='PLR uiedge v1':
            slot=v['slot']
            self.edge[slot]=v
            if v['phase']==1: self.open_holds[slot]=v
            elif (prior:=self.open_holds.get(slot)) and (v['us'],v['tid'])==(prior['us'],prior['tid']):
                self.open_holds.pop(slot)
        if typ in ('PLR uiwait v1','PLR uistall v1'):
            pending=typ=='PLR uistall v1'
            if (edge:=self.edge.pop(v['slot'],None)) and (edge['phase']==1)==pending and all(
                    v[k]==edge[k] for k in ('us','wait_us','kind')):
                v.update(pid=edge['pid'],tid=edge['tid'],peer_pid=edge['peer'] or None,phase=edge['phase'])
            interval=SLOTS[v['slot']]+('.pending' if pending else '.stack')
            self.context(v['us'],v['us']+v['wait_us'],interval)
            self.seq+=1
            rows=self.holds if pending else self.waits
            if pending:
                rows[:]=[e for e in rows if (e[2]['us'],e[2]['slot'])!=(v['us'],v['slot'])]
                heapq.heapify(rows)
            heapq.heappush(rows,(v['wait_us'],self.seq,v))
            if len(rows)>16: heapq.heappop(rows)
        if typ=='PLR ramfirst v1': self.faults.setdefault(str(v['cause']),v)
        if typ=='PLR icons v1' and len(self.icons)<24: self.icons.append(v)
        if typ=='PLR graphic v1' and len(self.graphics)<32: self.graphics.append(v)
        if typ=='PLR LCS v1' and len(self.lcs)<18: self.lcs.append(v)
        if typ=='PLR LCS v2' and len(self.lcs_detail)<18: self.lcs_detail.append(v)
        if typ in ('PLR ifname v1','PLR wlan v2','PLR wlan v3','PLR gpuack v1','PLR dhcpparent v1','PLR uiflow v1','PLR uiclock v1','PLR uievent v1'): self.last[typ]=v
        if typ=='PLR metal v1': self.kinds[ROLES[v['role']-1]+'.event'+str(v['event'])]+=1
        if typ=='PLR gpu v1': self.last['client.%d.%d'%(v['role'],v['stage'])]=v

    def summary(self):
        self.messages.drop()
        self.health.close_stats()
        memory={key:dict(records=[v['first'],*v['tail']],
                         omitted=self.typed[key]-1-len(v['tail']))
                for key,v in self.capacity.items()}
        return dict(health=self.health.report(self.space.tick),stream=self.messages.count,by_source=self.totals,observed=self.typed,last=self.last,
                    retirement_and_cost_us=self.pace,touch_batches_us=self.batches,
                    ram_capacity=memory,data_space_history=self.space.series(),
                    max_heartbeat_gap_us=self.gap_clock or None,peak_sample_us=self.high,
                    swipe=self.swipe.summary(),first_ram_fault=self.faults,metal=self.kinds,icons=self.icons,
                    settings_graphics=self.graphics,launch_records=self.lcs,launch_detail=self.lcs_detail,
                    longest_completed_ipc=[r for _,_,r in sorted(self.waits,reverse=True)],
                    longest_sampled_pending_ipc=[r for _,_,r in sorted(self.holds,reverse=True)],
                    ipc_pending_without_matching_end=self.open_holds,wait_records_lost=self.wait_drops,
                    input_windows=[r for _,_,r in sorted(self.slowest,reverse=True)],
                    scopes={'us':'device uptime. FXUI uses stream callback receipt, not event creation',
                            'retirement':'Software only. Latest cumulative snapshot per series. Moving means a move within 34 ms at both retirements in one gesture. No optical or panel rate.',
                            'touch':'Received, nonrepeated batches only. ATTN means first observation by the polling worker. HID covers accepted changes, not controller scans.',
                            'data_space':'APFS bytes for /private/var only. us = start on device, took_us = query duration. Resident Data backing is separate.',
                            'data_order':'Primary only. order counts selected records. rx_us is host arrival relative to the first complete line. A delayed or replayed line has no inferred device time or causal attribution.',
                            'ram_capacity':'order counts received records. T is nominal. ok=0 means no sample. rampack reports each pass in 4 KiB pages moved and 16 KiB groups dropped. Driver totals are cumulative. First and most recent 1023 per type.',
                            'context':'bounded nearby samples within 500 ms; no causal attribution',
                            'pending':'one window per input_us and hid. pending_max_age_us is the greatest observed lower bound. Only a matching software retirement closes it.',
                            'ipc':'peer_pid identifies the translated sync destination where known. Pending is a lower bound. No return is inferred from missing records',
                            'commands':'sampled wall time, not shader compile or GPU execution exclusively'})

def monitor(folder,meta):
    """Provisional snapshot, never a replacement for the closed capture proof."""
    require=session['require']
    token=folder.name
    require(meta.get('boot_id')==token and meta.get('privacy')==session['LOCAL_PROFILE'] and
            meta.get('redacted_lines')==0, 'local_capture_required')
    cap=session['capture_limit'](folder,meta,False,False)
    require(not (folder/'SIMULATION.txt').exists() and meta.get('simulation',False) is False and
            type(meta['bytes']) is int and 0<=meta['bytes']<=cap,'invalid_size')
    image=session['metadata'](folder,'boot.json')
    receipt=session['metadata'](folder,'submitted.json')
    require(receipt['requested_nonce']==token and image['image_sha256']==receipt['image'] and
            image['kernel']==receipt['kernel'] and receipt['partition_writes_requested'] is False and
            receipt['mode']=='boot-and-serve' and receipt['phase']=='fastboot-boot', 'wrong_boot')
    path=folder/'xnu.log'
    import stat
    require(all(stat.S_ISDIR(d.lstat().st_mode) for d in (folder.parent,folder)) and
            stat.S_ISREG(path.lstat().st_mode) and path.lstat().st_size>=meta['bytes'], 'missing_capture')
    # The receive worker publishes this aggregate after parsing that same
    # byte prefix. Do not hash a continuously growing 32 GiB capture here.
    health=meta['ui_health']
    updated=session['timestamp'](meta['updated'])
    age=max(0,(datetime.now().astimezone()-updated).total_seconds())
    heartbeat=health.get('host_heartbeat_age_s')
    warnings=list(health['warnings'])
    if issue:=plrspace.check_profile(health,image): warnings.append(issue)
    if age>12 and meta['state']=='receiving': warnings.append('collector_status_stale')
    if heartbeat is not None and age+heartbeat>75 and 'heartbeat_stale' not in warnings:
        warnings.append('heartbeat_stale')
    return dict(boot=token,provisional=True,verified_sha256=False,state=meta['state'],
                bytes_indexed=meta['bytes'],status_age_s=round(age,2),profile=meta['privacy'],
                last_rx=meta.get('last_byte'),image_expected=receipt['image'],warnings=warnings,health=health)

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('boot')
    choice=parser.add_mutually_exclusive_group()
    choice.add_argument('--live',action='store_true',help='read provisional local collector status, without opening USB')
    choice.add_argument('--extract-local',action='store_true',help='create private ui-events.local.jsonl')
    args=parser.parse_args()
    if not re.fullmatch('[0-9a-f]{16}',args.boot): raise SystemExit('invalid boot id')
    folder=ROOT/'work/full74/out'/args.boot
    scratch=None
    try:
        if args.live:
            print(json.dumps(monitor(folder,session['metadata'](folder,'xnu-usb.json')),indent=2,sort_keys=True))
            return
        if args.extract_local:
            b=session['metadata'](folder,'xnu-usb.json')
            if b.get('privacy')!=session['LOCAL_PROFILE']: raise SystemExit('not a local UI profile')
            session['capture_limit'](folder,b,False,False)
            scratch=tempfile.NamedTemporaryFile(mode='w',dir=folder,prefix='.ui-',delete=False,encoding='ascii')
        diag=Diagnostics(scratch)
        proof=session['audit'](args.boot,timed_row=diag.primary_row)
        out=diag.summary()
        if issue:=plrspace.check_profile(out['health'],session['metadata'](folder,'boot.json')):
            out['health']['warnings'].append(issue)
        out.update(boot=args.boot,image_sha256=proof['image_sha256'],capture=proof['primary']['capture'],
                   hardware_acceptance='unverified')
        if scratch:
            scratch.flush()
            os.fsync(scratch.fileno())
            scratch.close()
            dest=folder/'ui-events.local.jsonl'
            os.link(scratch.name,dest)
            out['private_messages']=dest.name
        print(json.dumps(out,indent=2,sort_keys=True))
    except (OSError,ValueError,KeyError,TypeError,session['Invalid']):
        raise SystemExit('capture invalid, incomplete, or local output already exists') from None
    finally:
        if scratch:
            scratch.close()
            Path(scratch.name).unlink(missing_ok=True)
if __name__=='__main__': main()
