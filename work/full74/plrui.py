# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Loss accounting and reversible local FXUI display, independent of the raw sink."""
from collections import Counter, deque
from datetime import datetime
import codecs
import json
import os
import re
import tempfile
import time
import zlib
import plrlogprivacy as wire
from plrprogress import DeviceProgress

NAMES=wire.UI_NAMES+('other',)
SLOTS=('SpringBoard','Preferences','backboardd','render','encode','completion')
KINDS=('unknown','error','activity','prior','after','baseline','priority')
EXEC=re.compile(rb'PLR (exec|exit request) (\d{1,10}) (SpringBoard|Preferences|backboardd)(?:\s|$)')
USB=re.compile(rb'QCOM USB LOSS overflow=(\d{1,20}) contention=(\d{1,20}) transport=(\d{1,20})')
ESCAPE=re.compile(rb'\\x([0-9a-f]{2})')
LEVELS={0:'default',1:'info',2:'debug',16:'error',17:'fault'}
TYPES={0x201:'create',0x202:'transition',0x203:'user_action',0x300:'trace',
       0x400:'log',0x480:'log',0x500:'timesync',0x700:'loss',0xa00:'statedump'}
IN_MEMORY=8*1024*1024


def gap_time_us(v):
    """Match GapAccumulator.event. Pending retire_us belongs to the prior frame."""
    at,retire,age,gap=v['input_us'],v['retire_us'],v['age_us'],v['gap_us']
    contact=v['hid'] and v['phase'] and at
    if v['kind']==3:
        end=at+age
        if contact and age>=100000 and end<1<<64 and (
                (v['f'] and 0<retire<=at and gap==end-retire) or
                not (v['f'] or retire or gap)):
            return end
    elif v['f'] and 100000<=gap<=retire and (
            (v['kind'] and contact and at+age==retire and age<=gap) or
            not (v['kind'] or at or age or v['hid'] or v['phase'])):
        return retire
    return None


def text(raw):
    return raw.decode('utf-8','surrogateescape')


def json_parts(message,ascii_only=True):
    """Serialize one complete event without allocating an unbounded string.

    An exceptionally long event uses a private anonymous file. Decode across
    chunk boundaries so an unaligned multibyte character stays intact.
    """
    body=message['text']
    if isinstance(body,str):
        yield json.dumps(message,ensure_ascii=ascii_only,separators=(',',':'))
        return
    with body:
        head={k:v for k,v in message.items() if k!='text'}
        yield json.dumps(head,ensure_ascii=ascii_only,separators=(',',':'))[:-1]+',"text":"'
        decode=codecs.getincrementaldecoder('utf-8')('surrogateescape')
        body.seek(0)
        while True:
            piece=body.read(64*1024)
            yield json.dumps(decode.decode(piece,final=not piece),ensure_ascii=ascii_only)[1:-1]
            if not piece: break
        yield '"}'


class Messages:
    """The emitter serializes fragments. Other XNU traffic can occur between them."""
    def __init__(self,spill=False,folder=None):
        self.parts=None
        self.count=Counter()
        self.frags=0
        self.bytes=bytearray()
        self.by_source=Counter()
        self.regressions=Counter()
        self.last_n={}
        # Bounded across all 43 source IDs. A sequence gap never shifts the
        # dictionary. A reference cannot become a new literal.
        self.literals={}
        self.gaps=Counter()
        self.spill=spill
        self.folder=folder
        self.file=None
        self.long_name=None

    def drop(self):
        if self.parts is not None: self.count['incomplete']+=1
        self.parts=None
        self.frags=0
        self.bytes.clear()
        if self.file is not None:
            self.file.close()
            self.file=None
        self.long_name=None

    def restart(self):
        self.drop()
        self.by_source.clear()
        self.regressions.clear()
        self.last_n.clear()
        self.literals.clear()

    def feed(self,line):
        if not line.startswith(b'FXUI '): return None
        frame=wire.ui_frame(line)
        if not frame:
            self.count['malformed']+=1
            self.drop()
            return None
        at,source,pid,n,kind,index,last,clipped,chunk,*timing=frame
        ref=len(timing)==6
        if ref:
            base,stamp,check=timing[3:]
            timing=timing[:3]
            value=self.literals.get((source,base%257))
            if not value or value[:3]!=(base,stamp,pid) or zlib.adler32(value[3])!=check:
                self.drop()
                self.count['unresolved_reference']+=1
                return None
            chunk=value[3]
            self.count['references']+=1
        key=(at,source,pid,n,kind,clipped,*timing)
        if not index:
            self.drop()
            self.parts=key
        if key!=self.parts or index!=self.frags:
            self.drop()
            self.count['orphan']+=1
            return None
        self.frags+=1
        if not ref and b'\\' in chunk:
            chunk=ESCAPE.sub(lambda m:bytes([int(m[1],16)]),chunk)
        if timing and self.file is None and len(self.bytes)+len(chunk)>IN_MEMORY:
            # The raw input is committed before the live decoder runs.
            # Do not allow an endless, syntactically valid chain to grow RAM.
            if not self.spill:
                self.count['oversize']+=1
                self.drop()
                return None
            self.long_name=NAMES[source-1]
            if source==len(NAMES):
                end=self.bytes.find(0)
                if end<0:
                    self.count['missing_label']+=1
                    self.drop()
                    return None
                self.long_name=text(self.bytes[:end])
                del self.bytes[:end+1]
            self.file=tempfile.TemporaryFile('w+b',dir=self.folder)
            self.file.write(self.bytes)
            self.bytes.clear()
        if self.file is not None:
            self.file.write(chunk)
        else:
            self.bytes.extend(chunk)
        if not timing and (len(self.bytes)>4096 or last and clipped and len(self.bytes)!=4096):
            self.drop()
            self.count['invalid_length']+=1
            return None
        if not last: return None
        if last==1 and timing and not ref and self.file is None and 12<=len(self.bytes)<=768:
            self.literals[source,n%257]=(n,at,pid,bytes(self.bytes))
        label=NAMES[source-1]
        name=label
        payload=self.bytes
        if self.file is not None:
            name=self.long_name
            payload=self.file
        elif source==len(NAMES):
            name,sep,payload=payload.partition(b'\0')
            if not sep:
                self.count['missing_label']+=1
                self.drop()
                return None
            name=text(name)
        if last==2 and payload:
            self.count['invalid_length']+=1
            self.drop()
            return None
        msg=dict(callback_us=at,source=name,source_id=source,pid=pid,sequence=n,
                 truncated=bool(clipped),text=self.file if self.file is not None else text(payload),formatted=last!=2)
        if self.file is not None:
            self.count['streamed_large']+=1
            self.file=None   # json_parts owns the file for this complete event.
        if timing:
            ticks,tid,level=timing
            typ=TYPES.get(kind,'signpost' if kind>>8==6 else 'other')
            if typ=='loss': self.count['stream_loss_events']+=1
            msg.update(kind=LEVELS.get(level,'unknown') if typ in ('log','trace') else typ,
                       event_type=kind,level=level,mach_ticks=ticks,thread_id=tid)
            if last==2: self.count['format_unavailable']+=1
            previous=self.last_n.get(source,0)
            if n>previous+1: self.gaps[label]+=n-previous-1
            elif n<=previous:
                self.count['sequence_regressions']+=1
                self.regressions[source]+=1
            self.last_n[source]=max(previous,n)
        else:
            msg['kind']=KINDS[kind]
        self.parts=None
        self.drop()
        self.count['messages']+=1
        self.count['clipped']+=clipped
        self.by_source[source]+=1
        return msg


class Health:
    """For both live CDC and offline audit. No message text enters a health report."""
    def __init__(self,folder=None):
        self.messages=Messages(spill=True,folder=folder)
        self.device=DeviceProgress()
        self.loss=None
        self.os_counts=None
        self.reopens=0
        self.os_resets=0
        self.usb_queue=None
        self.usb_peak={}
        self.usb_queue_reports=0
        self.notices=self.loss_resets=self.opens=0
        self.stream=self.flow=self.event=self.clock=None
        self.slots=set()
        self.active=set()
        self.slot_touch={}
        self.touch=self.preferences=False
        self.counters={}
        self.past=Counter()
        self.heartbeat_ns=None
        self.fxui_ns=self.fxui_epoch_ns=None
        self.fxui_wall=None
        self.latest_us=0
        self.gpu_threads={}
        self.gpu_status=Counter()
        self.gpu_ack=None
        self.history_slots=set()
        self.owners={}
        self.last_touch_ms=0
        self.last_progress_us=0
        self.last_message_us=0
        self.current_messages=0
        self.resets=0
        self.unmarked_epochs=0
        self.uncertain=False
        self.first_heartbeat_us=None
        self.incomplete_stats=0
        self.last_missing_stats=[]
        self.closed_stats_key=None

    def close_stats(self):
        # On the serial emitter uistream precedes flow and ALL 43 uistat
        # records, including idle roles. Never declare loss mid-write.
        if not self.stream: return
        stamp=self.stream['us']
        if self.closed_stats_key==(self.resets,stamp): return
        self.closed_stats_key=(self.resets,stamp)
        self.last_missing_stats=[s for s in NAMES if self.counters.get(s,{}).get('us')!=stamp]
        if self.last_missing_stats: self.incomplete_stats+=1

    def change_owner(self,name,pid):
        # Track current bindings separately from observations earlier in the boot.
        # Even a reused PID denotes a new exec generation.
        role=SLOTS.index(name)
        affected={2,3,4,5} if role==2 else {role}
        self.slots-=affected
        self.active-=affected
        for slot in affected: self.slot_touch.pop(slot,None)
        if role==2:
            self.gpu_threads.clear()
            self.gpu_ack=None
        if role==1: self.preferences=bool(pid)
        self.owners[name]=pid

    def touch_at(self,ms):
        self.touch=True
        self.last_touch_ms=max(ms,self.last_touch_ms)
        # Expire each role on the advancing input clock even during a drag
        # with no idle gaps. Normal output cadence is 500 ms.
        for slot in list(self.active):
            if self.last_touch_ms-self.slot_touch[slot]>2000: self.active.discard(slot)

    def stream_epoch(self,uncertain=False):
        self.close_stats()
        self.uncertain=uncertain
        self.unmarked_epochs+=int(uncertain)
        self.first_heartbeat_us=None
        self.past.update({s:r['missing_at_report'] for s,r in self.counters.items()})
        self.counters.clear()
        self.messages.restart()
        self.device.space.restart()
        self.flow=self.stream=self.event=self.clock=self.heartbeat_ns=None
        self.fxui_epoch_ns=None
        self.current_messages=self.last_progress_us=self.last_message_us=0
        self.gpu_threads.clear()
        self.gpu_ack=None
        self.touch=False
        self.preferences=bool(self.owners.get('Preferences'))
        self.active.clear()
        self.slot_touch.clear()
        self.slots.clear()
        self.last_touch_ms=0
        self.resets+=1

    def feed(self,line,now_ns=None,wall=None):
        # No parsing of nested markers from an OS message body.
        if line.startswith(b'FXUI '):
            msg=self.messages.feed(line)
            if msg:
                self.fxui_ns=self.fxui_epoch_ns=now_ns
                self.fxui_wall=wall.isoformat(timespec="milliseconds") if isinstance(wall,datetime) else wall
                self.latest_us=max(self.latest_us,msg['callback_us'])
                self.last_message_us=msg['callback_us']
                self.current_messages+=1
                if msg['source_id']==4 and self.owners.get('Preferences',msg['pid'])==msg['pid']:
                    self.preferences=True
                    if isinstance(msg['text'],str) and (ui:=re.fullmatch(
                            r'PLR wifiui v1 (installed=[01]|transport=-?[012]|offered=[01] sharing=[01]|unpinned)', msg['text'])):
                        calls=self.device.wifi.setdefault('ui_calls',Counter())
                        calls[ui[1]]+=1
                if (msg['source_id']==1 and self.owners.get('backboardd',msg['pid'])==msg['pid'] and
                        isinstance(msg['text'],str) and msg['text'].startswith('PLR gputhread ')):
                    row=wire.ui_metric(msg['text'].encode('utf-8','surrogateescape'))
                    if row:
                        v=row[1]
                        self.gpu_status[f"{v['role']}.{v['status']}"]+=1
                        if v['status']!=4: self.gpu_threads[str(v['role'])]=v
            return msg
        self.device.feed(line)
        # The independent RAM timer (Group.cpp/plrDataUs) and statfs
        # worker (PlrDataSpace.h/plrUiNow) both use mach_absolute_time.
        # Take only accepted records, never quoted text or a raw Mach tick.
        if line.startswith(b'PLR ramwatch '):
            self.latest_us=max(self.latest_us,self.device.ram_latest.get('ramwatch',{}).get('us',0))
        elif line.startswith((b'PLR fswatch ',b'PLR fsbegin ',b'PLR fsstat ')):
            self.latest_us=max(self.latest_us,self.device.space.last_us or 0)
        if line.startswith(b'FXLOG local stream open '):
            if self.opens or self.stream or self.current_messages: self.stream_epoch()
            self.opens+=1
        elif m:=EXEC.match(line):
            name=m[3].decode('ascii')
            pid=int(m[2])
            if m[1]==b'exec': self.change_owner(name,pid)
            elif self.owners.get(name,pid)==pid: self.change_owner(name,0)
        elif line.startswith(b'QCOM USB LOSS '):
            if m:=USB.fullmatch(line):
                loss=dict(zip(('overflow','contention','transport'),map(int,m.groups())))
                if self.loss and any(loss[k]<v for k,v in self.loss.items()): self.loss_resets+=1
                self.loss=loss
                self.notices+=1
        elif re.fullmatch(rb'PLR uireopen v1 us=\d{1,20} callbacks=\d{1,20} last_us=\d{1,20}',line):
            self.reopens+=1
        elif line.startswith(b'PLR osloss '):
            row=wire.ui_metric(line)
            if row:
                v=row[1]
                if self.os_counts and any(v[k]<previous for k,previous in self.os_counts.items()):
                    self.os_resets+=1
                self.os_counts=v
                self.latest_us=max(self.latest_us,v['us'])
        elif line.startswith(b'PLR usbq '):
            row=wire.ui_metric(line)
            if row:
                v=row[1]
                self.usb_queue=v
                self.usb_queue_reports+=1
                cap=str(v['capacity'])
                self.usb_peak[cap]=max(v['peak'],self.usb_peak.get(cap,0))
        elif line.startswith(b'PLR S3910 first HID report '):
            self.touch=True
        elif line.startswith((b'PLR ui',b'PLR gap ',b'PLR swipe ',b'PLR gpuack ')):
            parsed=wire.ui_metric(line)
            if not parsed: return None
            kind,v=parsed
            if 'us' in v and kind!='PLR uiipc v1': self.latest_us=max(self.latest_us,v['us'])
            if kind=='PLR uistream v1':
                if self.stream and v['callbacks']<self.stream['callbacks']:
                    # With no open marker we cannot attribute the already
                    # received events around a restart to either generation.
                    self.stream_epoch(uncertain=True)
                elif self.stream and v['us']!=self.stream['us']:
                    self.close_stats()
                if self.first_heartbeat_us is None: self.first_heartbeat_us=v['us']
                if (not self.stream or v['callbacks']!=self.stream['callbacks'] or
                        v['last_us']!=self.stream['last_us']): self.last_progress_us=v['us']
                self.stream=v
                self.heartbeat_ns=now_ns
            elif kind=='PLR gpuack v1': self.gpu_ack=v
            elif kind=='PLR uiflow v1': self.flow=v
            elif kind=='PLR uiclock v1': self.clock=v
            elif kind=='PLR uievent v1': self.event=v
            elif kind=='PLR uistat v2':
                src=v['src']
                duplicates=self.messages.regressions[src]
                decoded=self.messages.by_source[src]-duplicates
                self.counters[NAMES[src-1]]=dict(sent=v['sent'],received=decoded,us=v['us'],
                    attempts=v['attempts'],write_failures=v['attempts']-v['sent'],
                    regressions=duplicates,uncertain_epoch=self.uncertain,
                    missing_at_report=0 if self.uncertain else max(0,v['sent']-decoded),
                    extra=0 if self.uncertain else max(0,decoded-v['sent']),
                    input=v['input'],miss=v['miss'],queued=v['queued'])
            elif kind=='PLR uilag v1':
                # plr_ui_ms is absolute uptime in milliseconds, unlike
                # uiipc.us (accumulated work) or the nominal Data T label.
                if v['ms']<=(2**64-1)//1000:
                    self.latest_us=max(self.latest_us,1000*v['ms'])
                self.history_slots.add(v['slot'])
                if self.owners.get(SLOTS[min(v['slot'],2)])==0: return None
                self.slots.add(v['slot'])
                if v['touch'] and v['touch']+2000>=self.last_touch_ms:
                    self.touch_at(v['touch'])
                    if not v['pre']:
                        slot=v['slot']
                        self.slot_touch[slot]=max(self.slot_touch.get(slot,0),v['touch'])
                        self.active.add(slot)
            elif kind=='PLR gap v1':
                end=gap_time_us(v)
                if end is not None:
                    self.latest_us=max(self.latest_us,end)
                    if v['hid']: self.touch_at(v['input_us']//1000)
            elif kind=='PLR swipe v1':
                if v['n'] and v['f'] and 0<v['valid_us']<=v['start_us']<=v['post_us']<=v['retire_us']:
                    self.latest_us=max(self.latest_us,v['retire_us'])
                    if v['hid'] and v['phase'] and 0<v['hid_us']<=v['valid_us']:
                        self.touch_at(v['hid_us']//1000)
        return None

    def report(self,now_ns=None):
        age=None
        if self.heartbeat_ns is not None and now_ns is not None:
            age=round(max(0,now_ns-self.heartbeat_ns)/1e9,2)
        owed=set(range(6)) if self.touch else set()
        if not self.preferences: owed.discard(1)
        warnings=[]
        age_fx=None if now_ns is None or self.fxui_ns is None else round(max(0,now_ns-self.fxui_ns)/1e9,3)
        if age_fx is not None and age_fx>75: warnings.append('fxui_stale')
        if self.messages.count['unresolved_reference']: warnings.append('unresolved_reference')
        if not self.current_messages: warnings.append('no_completed_messages')
        if self.stream:
            us=self.stream['us']
            if self.stream['callbacks']==0: warnings.append('no_stream_callbacks')
            if us-self.last_progress_us>75000000 or (self.stream['last_us'] and us-self.stream['last_us']>75000000):
                warnings.append('callbacks_stalled')
            if self.last_message_us and us-self.last_message_us>75000000: warnings.append('messages_stalled')
            if self.stream['errors'] or self.stream['missing']: warnings.append('callback_error')
            if any(us-self.counters.get(name,{}).get('us',self.first_heartbeat_us)>75000000 for name in NAMES):
                warnings.append('source_stats_stale')
        if self.incomplete_stats: warnings.append('source_stats_incomplete')
        if self.unmarked_epochs: warnings.append('stream_epoch_uncertain')
        if self.messages.count['sequence_regressions']: warnings.append('sequence_regression')
        if self.messages.count['stream_loss_events'] or (self.os_counts and self.os_counts['stream']):
            warnings.append('system_stream_loss')
        if self.os_resets: warnings.append('os_counter_regression')
        if self.os_counts and self.latest_us-self.os_counts['us']>75000000: warnings.append('os_counters_stale')
        if self.messages.count['format_unavailable']: warnings.append('format_unavailable')
        if any(r['write_failures'] for r in self.counters.values()): warnings.append('writer_failure')
        failures={role:v['status'] for role,v in self.gpu_threads.items() if v['status'] in (1,2,3)}
        if failures: warnings.append('gpu_role_registration_failed')
        if self.gpu_ack and self.gpu_ack['rc']: warnings.append('gpu_registration_rejected')
        # Host RX time and device uptime are independent. Either can show
        # a stale heartbeat even while other bytes are still arriving.
        device_age=max(0,self.latest_us-self.stream['us']) if self.stream else None
        if self.stream is None: warnings.append('no_heartbeat')
        elif device_age>75000000 or (age is not None and age>75): warnings.append('heartbeat_stale')
        if self.event and (self.event['event'] in (2,3) or self.event['error']): warnings.append('stream_stopped_or_failed')
        if self.flow and (self.flow['write_errors'] or self.flow['format_failed']): warnings.append('emitter_error')
        if self.loss and any(self.loss.values()): warnings.append('usb_loss')
        # usbq first appears at half capacity, then repeats until at or below
        # a quarter. Do not declare recovery in the middle of the hysteresis.
        if self.usb_queue and self.usb_queue['pending']*4>self.usb_queue['capacity']:
            warnings.append('usb_backlog')
        if self.messages.gaps or any(r['missing_at_report'] for r in self.counters.values()) or any(self.past.values()):
            warnings.append('message_count_gap')
        if any(self.messages.count[k] for k in ('incomplete','malformed','orphan','invalid_length','missing_label')):
            warnings.append('fragment_loss')
        if self.touch and owed-self.active: warnings.append('interaction_slots_missing')
        progress=self.device.report(self.latest_us)
        warnings.extend(progress['data_space']['warnings'])
        ram=progress['ram']
        if ram['backing'] and ram['backing']['high'] and not ram['backing']['stale']:
            warnings.append('ram_resident_high')
        if ram['apfs'].get('checksum_lines'): warnings.append('data_checksum_failure_observed')
        if ram['apfs'].get('explicit_errno92'): warnings.append('data_eilseq_observed')
        if ram['apfs'].get('explicit_enospc'): warnings.append('data_enospc_observed')
        if ram['first_faults'] or ram['failure_reports'] or any(ram['peak_observed'].get(k) for k in ('full','alloc','short')):
            warnings.append('ram_io_failure_observed')
        watch=ram['latest'].get('ramwatch')
        if ram['watch_gaps']: warnings.append('ram_watch_incomplete')
        if ram['consecutive_unavailable']>=2: warnings.append('ram_watch_blocked')
        if watch and self.latest_us-watch['us']>100000000: warnings.append('ram_watch_stale')
        if not watch and ram['latest'] and self.latest_us>180000000: warnings.append('ram_watch_missing')
        if progress['exit_signals'].get('SpringBoard.5',0)>=2:
            warnings.append('repeated_springboard_sigtrap')
        return dict(idle_reopen_attempts=self.reopens,last_fxui_rx_ns=self.fxui_ns,last_fxui_rx=self.fxui_wall,host_fxui_gap_s=age_fx,
                    last_current_callback_us=self.last_message_us or None,
                    os_loss_records=self.messages.count['stream_loss_events'],os_dropped_messages=self.os_counts,os_counter_regressions=self.os_resets,
                    device_observations=progress,usb_loss_notices=self.notices,usb_lost_bytes_last_cumulative=self.loss,
                    last_usb_queue=self.usb_queue,usb_queue_reports=self.usb_queue_reports,usb_peak_by_capacity=dict(self.usb_peak),
                    usb_counter_regressions=self.loss_resets,stream_opens=self.opens,
                    current_epoch_messages=self.current_messages,stream_resets=self.resets,last_heartbeat=self.stream,host_heartbeat_age_s=age,last_flow=self.flow,
                    unmarked_restarts=self.unmarked_epochs,current_epoch_uncertain=self.uncertain,
                    incomplete_source_reports=self.incomplete_stats,last_closed_report_missing=self.last_missing_stats,
                    last_stream_event=self.event,clock=self.clock,
                    device_us_since_heartbeat=device_age,
                    decoder=dict(self.messages.count),pending_fragments=self.messages.frags,
                    completed_sequence_gaps=dict(self.messages.gaps),prior_epoch_missing=dict(self.past),
                    by_source_at_last_report=self.counters.copy(),touch_observed=self.touch,
                    preferences_observed=self.preferences,slots_observed=sorted(self.slots),
                    active_slots=sorted(self.active),all_slots_ever=sorted(self.history_slots),
                    current_pids=self.owners.copy(),gpu_threads=self.gpu_threads.copy(),
                    gpu_status_counts=dict(self.gpu_status),gpu_ack=self.gpu_ack,
                    gpu_unresolved_status=failures,slot_last_touch_ms={str(k):v for k,v in self.slot_touch.items()},
                    missing_after_touch=[SLOTS[i] for i in sorted(owed-self.active)],warnings=warnings)


class LocalView:
    """Append decoded private text to live.log. The CDC file remains byte authoritative."""
    def __init__(self,folder,limit):
        self.folder=folder
        self.limit=limit
        self.fd=None
        self.failed=None
        self.health=Health(folder)
        self.carry=b''
        self.continuing=False
        self.start=time.monotonic_ns()
        self.points=deque([(self.start,0)])
        self.total=0
        self.banner=False

    def _write(self,data):
        if self.failed or not data: return
        try:
            if self.fd is None:
                self.fd=os.open(self.folder/'live.log',os.O_CREAT|os.O_APPEND|os.O_WRONLY|os.O_NOFOLLOW,0o600)
                os.fchmod(self.fd,0o600)
            buf=memoryview(data)
            while buf:
                n=os.write(self.fd,buf)
                if not n: raise OSError('partial live view')
                buf=buf[n:]
        except OSError as exc:
            self.failed=type(exc).__name__

    def record(self,data,src='XNU',received_ns=None,received=None):
        now=received_ns if received_ns is not None else time.monotonic_ns()
        self.total+=len(data)
        if now-self.points[-1][0]>=1_000_000_000:
            self.points.append((now,self.total))
            while len(self.points)>1 and now-self.points[1][0]>=60_000_000_000: self.points.popleft()
        lines=(self.carry+data).split(b'\n')
        self.carry=lines.pop()
        if not lines and len(self.carry)<65536: return
        stamp=datetime.now().strftime('%H:%M:%S.%f')[:-3].encode()+b'  XNU    '
        buf=bytearray()
        for raw in lines:
            line=raw.rstrip(b'\r')
            if self.continuing:
                buf.extend(raw+b'\n')
                self.continuing=False
                continue
            if line==b'PLR XNU USB CDC ACM v1': self.banner=True
            msg=self.health.feed(line,now,received)
            if msg:
                buf.extend(stamp+b'FXUI ')
                # JSON escaping is reversible and prevents embedded newlines
                # from masquerading as fresh console events.
                for part in json_parts(msg,False):
                    buf.extend(part.encode('utf-8','backslashreplace'))
                    if len(buf)>=65536:
                        self._write(buf)
                        buf.clear()
                buf.extend(b'\n')
            elif not line.startswith(b'FXUI ') or line.startswith(b'FXUI v3 ') or wire.ui_frame(line) is None:
                buf.extend(stamp+raw+b'\n')
        if len(self.carry)>=65536:
            buf.extend((b'' if self.continuing else stamp)+self.carry)
            self.continuing=True
            self.carry=b''
        self._write(buf)

    def report(self,stats,remaining_s):
        now=time.monotonic_ns()
        d=self.health.report(now)
        if self.failed: d['secondary_view_error']=self.failed
        while len(self.points)>1 and now-self.points[1][0]>=60_000_000_000: self.points.popleft()
        # The last sample before the window may precede a long idle period.
        # Its byte counter is still the right baseline, its timestamp is not.
        _,base=self.points[0]
        elapsed=min(60,(now-self.start)/1e9)
        rate=(self.total-base)/elapsed if elapsed>0 else 0
        remaining=max(0,self.limit-self.total)
        left=remaining/rate if rate else None
        d.update(recent_bytes_s=round(rate,1),rate_window_s=round(elapsed,2),
                 capacity_remaining_bytes=remaining,estimated_capacity_s=int(left) if left is not None else None,
                 deadline_remaining_s=int(max(0,remaining_s)))
        if elapsed>=10 and left is not None and left<remaining_s: d['warnings'].append('size_before_time_limit')
        stats['ui_health']=d

    def flush(self,src='XNU'):
        if self.carry: self._write(self.carry)
        self.carry=b''
        self.health.messages.drop()
        self.health.close_stats()
        if self.fd is not None:
            try: os.close(self.fd)
            except OSError as exc: self.failed=type(exc).__name__
            self.fd=None
