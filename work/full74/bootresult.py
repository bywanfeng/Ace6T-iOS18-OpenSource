"""Read-only evidence extraction. A USB receipt, exec or frame cannot prove a desktop."""
import bisect, datetime, functools, hashlib, json, os, re, stat, sys
from collections import deque
from pathlib import Path
import io, runpy

# Keep isolated historical copies usable without requiring sys.path changes.
_trap_path=Path(__file__).with_name('plrtrap.py')
_trap=runpy.run_path(str(_trap_path)) if _trap_path.is_file() else None

FIRST=b'PLR FIRST panic(cpu'
BARE=re.compile(rb'(?<!PLR FIRST )panic\(cpu [0-9]+ caller ')
# 22G100 watchdogd 0x100008c28 / 0x100008c70 / 0x100008efc.
# The service table beginning at 0x100008da0 also lists healthy services.
WD_HEAD=re.compile(rb'^(?:PLR FIRST )?panic\(cpu \d+ caller [^)\r\n]+\):\s*userspace watchdog timeout:\s*'
                   rb'no successful checkins from ([\w.-]+) \((\d+) induced crashes\)')
MILESTONES={
    'arm_init':rb'PLR110  XNU arm_init',
    'lease':rb'PLR volume lease result 0\b',
    'root':rb'PLR root selected=(\w+) mounted=\1 APFS auth=\w+ VerifiedRoot=0\b',
    'volumes':rb'PLR volumes: status=0 phase=0 slot=3 published=3\b',
    'launchd':rb'PLR exec 1 launchd\b',
    'shared_cache':rb'PLR PID1 cache map files=\d+ mappings=\d+ result=0\b',
    'launchd_hello':rb'hello, launchd UUID: ',
    'early_boot':rb'Early boot complete\. Continuing system boot\.',
    'software_aes':rb'SoftwareAES: IOAESAccelerator registered',
    'quiet':rb'PLR quiet end pid=\d+ rc=0 ticks=\d+ busy=0\b',
    'system':rb'PLR SystemOS mount and identity=0\b',
    'data':rb'PLR Data mount and identity=0\b',
    'accelerator':rb'PLR IOAcceleratorES (?:existing|matches)=1\b',
    'springboard_exec':rb'PLR exec \d+ SpringBoard\b',
    'backboardd_exec':rb'PLR exec \d+ backboardd\b',
    'backboardd_reply':rb'watchdog poll for service backboardd returned successfully',
    'copy':rb'PLR110 display: first successful CPU copy',
    'retire':rb'PLR110 display: first original-family queue retirement',
    'input_driver':rb'PLR S3910 IOHIDEventDriver integrated',
    'sensor':rb'PLR S3910 first sensor contacts=[1-9]',
    'down':rb'PLR S3910 first HID report contacts=[1-9]',
    'up':rb'PLR S3910 first HID report contacts=0\b',
}
WATCH=re.compile(rb'(?:crashing service com[.]apple[.](\w+) with reason|watchdog poll for service (\w+) returned successfully)')
LAST=re.compile(rb'PLR (?:progress T\d+ |panel T\d+ |time T\d+ |copy F\d+ |A829 |SMP |touch lift=|IOAcceleratorES |first rejected surface |SpringBoard exit\(2\) |exit request \d+ SpringBoard |SIGKILL |S3910 first (?:HID reject|poll error)|lsgroup T\d+ )[^\r\n]{0,384}')

# Samples are not atomic. A T label identifies a sample batch, not a process lifetime.
ACTION=re.compile(rb'PLR (exec|exit request) (\d+) ([\w.]+)(?: wait-status=([0-9a-f]+))?')
STACK=re.compile(rb'PLR (task|link|active|wait|worker) T(\d+) ([\w.]+) ([^\r\n]{1,300})')
IPC=re.compile(rb'PLR ipc T(\d+) tid=(\d+) link=(-?\d+) peer=(-?\d+)')
LSWORK=re.compile(rb'PLR lswork T(\d+) tid=(\d+) unix=\d+ cpu=\d+ hint=(\d+) state=([0-9a-f]+)')
CSREAD=re.compile(rb'PLR \+(\d+)s PID1 calls=(\d+) in=\d+ out=\d+ lastErr=\d+/\d+ CSread=(\d+)MiB ready=(\d+)\b')
EXIT_STACK=re.compile(rb'PLR (\w+) pid=(\d+) sig=(\d+) base=([0-9a-f]+) cacheSlide=([0-9a-f]+)'
                      rb'(?: n=(\d{1,2}) err=(-?\d+) trunc=([01]))?(?=\r?\n)')
PC_WORD=rb'(?:[0-9a-f]{8,16}|0)'
OLD_PC=re.compile(rb'\r?\n +(?:PC )?('+PC_WORD+rb'(?: '+PC_WORD+rb'){0,3})(?:  open=[0-9a-f]+)?(?=\r?\n)')
SB_PC=re.compile(rb'PLR SBpc pid=(\d+) i=(\d{1,2}) ('+PC_WORD+rb'(?: '+PC_WORD+rb'){3})(?=\r?\n)')
# A long CF note can lose its newline at the console limit. Round 45
# delivered the next note on the same line. Keep the complete reason.
SB_NOTE=re.compile(rb'PLR SBnote pid=(\d+) src=(CF|Foundation|SpringBoard|cxxabi) slot=([12]) cut=([01]) msg=([^\r\n]{1,223}?)(?=\r?\n|PLR SBnotes? pid=\d+ )')
SB_NOTES=re.compile(rb'PLR SBnotes pid=(\d+) read=([0-9a-f]+) messages=(\d+)(?=\r?\n)')
SB_WI=re.compile(rb'PLR SBwi pid=(\d+) stage=(\w+) flags=([0-9a-f]+) err=(\d+) kr=(\d+) app=([01])(?=\r?\n)')
LS_SCAN=re.compile(rb'PLR LS(?:dir (?:bulk|readdir)|app|vol) pid=\d+/[^\r\n]{1,115}(?=\r?\n)')
QUEUE=re.compile(rb'checkin with service: (\w+) \(\d+ induced crashes\) returned not alive with context:\s*unresponsive dispatch queue\(s\): ([^\r\n]{1,160})')
TRACK={'SpringBoard','backboardd','CommCenter','thermalmonitord','audiomxd','lsd','watchdogd','com.apple.datamigrator'}
MONITORED=('SpringBoard','backboardd','thermalmonitord','CommCenter','audiomxd')
SIGNAL=re.compile(rb'PLR SIGKILL target=(\d+) context=(-?\d+)/([^\r\n ]+) ns=(\d+) code=0x([0-9a-f]+)')
EARLY_ERROR=re.compile(rb'PLR (?:PID1 cache map files=\d+ mappings=\d+ result=-?[1-9a-f]|IOAcceleratorES unavailable rc=|boot lease failure |volume lease result [1-9a-f]|'
                       rb'volumes: (?:status=[1-9a-f]|handoff|missing|boot window|IOStorageFamily|incompatible)|(?:SystemOS|Data) mount and identity=-?[1-9a-f]|'
                       rb'first rejected surface |SPI4 (?:setup=|acquire failed|display or nub unavailable)|touch: no SPI lease|'
                       rb'S3910 (?:start=-?[1-9]|first (?:poll error|HID reject)|HID (?:allocation failed|registration unavailable|start failed)))[^\r\n]{0,192}')

def exit_traces(data):
    # Respawns carry separate PIDs. Panic replay can fill holes in the
    # first record, but conflicting rows must not be spliced.
    numbered={}
    for m in SB_PC.finditer(data):
        start=int(m[2])
        if start%4 or start>=32:continue
        numbered.setdefault((int(m[1]),start),set()).add(tuple(m[3].decode().split()))
    seen=set()
    for m in EXIT_STACK.finditer(data):
        pid=int(m[2])
        row=dict(offset=m.start(),name=m[1].decode(),pid=pid,signal=int(m[3]),
                 base=m[4].decode(),cache_slide=m[5].decode())
        end=m.end()
        if m[6]:
            n=int(m[6])
            if n>32 or m[1]!=b'SpringBoard' or m[3]!=b'6' or m[0] in seen:continue
            seen.add(m[0])
            pcs=[None]*n
            for i in range(0,n,4):
                copies=numbered.get((pid,i),set())
                if len(copies)==1:
                    pcs[i:i+4]=next(iter(copies))[:n-i]
            row.update(expected=n,unwind_error=int(m[7]),truncated=m[8]==b'1',
                       missing_indices=[i for i,v in enumerate(pcs) if v is None])
        else:
            pcs=[]
            while len(pcs)<32 and (line:=OLD_PC.match(data,end)):
                if not pcs and b'PC ' not in line[0]:break
                pcs.extend(line[1].decode().split())
                end=line.end()
                if len(pcs)%4:break
        yield dict(row,text=data[m.start():end].decode(),addresses=pcs)

def springboard_trace(history,data):
    runs=[]; pending={}
    for event in history:
        if event['name']!='SpringBoard':continue
        pid=event['pid']
        if event['event']=='exec':
            pending[pid]=dict(pid=pid,exec_offset=event['offset'])
            runs.append(pending[pid])
            continue
        run=pending.pop(pid,None)
        if run is None:
            run=dict(pid=pid)
            runs.append(run)
        run.update(exit_offset=event['offset'])
        for key in ('signal','exit_code','wait_status'):
            if key in event:run[key]=event[key]
    aborts=[r for r in runs if r.get('signal')==6]
    return dict(runs=runs,execs=sum('exec_offset' in r for r in runs),
                paired_exits=sum('exit_offset' in r and 'exec_offset' in r for r in runs),
                latest_exec=next((r for r in reversed(runs) if 'exec_offset' in r),None),
                sigabrt=len(aborts),first_abort=aborts[0] if aborts else None,
                abort_pids=list(dict.fromkeys(r['pid'] for r in aborts)),
                notes=[dict(offset=m.start(),pid=int(m[1]),source=m[2].decode(),slot=int(m[3]),
                            truncated=m[4]==b'1',text=m[5].decode('ascii','replace')) for m in SB_NOTE.finditer(data)],
                note_status=[dict(offset=m.start(),pid=int(m[1]),read_mask=m[2].decode(),messages=int(m[3]))
                             for m in SB_NOTES.finditer(data)],
                work_intervals=[dict(offset=m.start(),pid=int(m[1]),stage=m[2].decode(),flags=m[3].decode(),
                                     errno=int(m[4]),kr=int(m[5]),app=bool(int(m[6]))) for m in SB_WI.finditer(data)])

def service_trace(data):
    current,exits,history={},set(),[]
    latest_exec={}
    for m in ACTION.finditer(data):
        name=m[3].decode()
        if name not in TRACK:continue
        pid=int(m[2])
        row=dict(offset=m.start(),name=name,pid=pid,event=m[1].decode())
        if m[1]==b'exec':
            current[name]=pid
            latest_exec[name]=m.start()
            exits.discard((name,pid))
        else:
            exits.add((name,pid))
            if m[4]:
                status=int(m[4],16)
                row['wait_status']=m[4].decode()
                if status&127==0:row['exit_code']=(status>>8)&255
                elif status&127!=127:row['signal']=status&127
        history.append(row)
    peers={(m[1],m[2]):dict(offset=m.start(),link=int(m[3]),peer=int(m[4])) for m in IPC.finditer(data)}
    samples,links,stacks,low={}, {}, {}, []
    last_task,previous={},{}
    for m in LSWORK.finditer(data):
        links[m[1],'lsd',m[2]]=dict(offset=m.start(),tid=int(m[2]),hint=int(m[3]),state=m[4].decode(),
                                    ipc=peers.get((m[1],m[2])))
    for m in STACK.finditer(data):
        kind,t,name,detail=m.groups()
        name=name.decode()
        if name not in TRACK:continue
        key=t,name
        if kind==b'task':
            if pid:=re.match(rb'p(\d+) ',detail):
                samples[key]=(int(pid[1]),m.start())
                last_task[name]=dict(sample=int(t),pid=int(pid[1]),offset=m.start(),line=m[0].decode('utf8','replace'))
            continue
        if kind==b'link':
            if tid:=re.match(rb'hop=(\d+) tid=(\d+) owner=(\d+) ',detail):
                link=dict(offset=m.start(),tid=int(tid[2]),owner=int(tid[3]),ipc=peers.get((t,tid[2])))
                links[t,name,tid[2]]=link
                if tid[1]==b'0':links[key]=link
            continue
        pid,begin=samples.get(key,(None,None))
        error=re.search(rb'\berr=(\d+)\b',detail)
        reasons=[]
        if pid is None:reasons.append('missing-task')
        if not error or int(error[1]):reasons.append('incomplete-unwind')
        elif not re.fullmatch(rb'(?:tid=\d+ )?err=0(?: [0-9a-f]+)+',detail) or m.end()==len(data):
            reasons.append('partial-or-interleaved')
        if (name,pid) in exits:reasons.append('exit-request-seen')
        if pid is not None and current.get(name,pid)!=pid:reasons.append('different-exec-pid')
        if begin is not None and latest_exec.get(name,-1)>begin:reasons.append('later-exec')
        worker=re.match(rb'tid=(\d+) ',detail) if kind==b'worker' else None
        item=dict(offset=m.start(),task_offset=begin,sample=int(t),pid=pid,name=name,kind=kind.decode(),
                  link=links.get((t,name,worker[1]) if worker else key),
                  unwind_error=int(error[1]) if error else None)
        if worker:item['tid']=int(worker[1])
        if reasons:
            low.append(dict(item,reasons=reasons))
        else:
            item['line']=m[0].decode('utf8','replace')
            # Distinct LS workers can be sampled at the same T.
            stacks[name+(' worker '+worker[1].decode() if worker else '')]=item
    # A new task header supersedes every thread of its old sample, even
    # if the new stack has no FP, fails to unwind or never makes it to USB.
    for name,row in last_task.items():
        row['link']=links.get((str(row['sample']).encode(),name))
        row['superseded']=((name,row['pid']) in exits or current.get(name,row['pid'])!=row['pid']
                           or latest_exec.get(name,-1)>row['offset'])
    for key,item in list(stacks.items()):
        if last_task[item['name']]['offset']!=item['task_offset']:previous[key]=stacks.pop(key)
    return dict(lifecycle=history[-32:],latest_exec=latest_exec,last_task=last_task,
        latest_samples=stacks,previous_samples=previous,uncertain_samples=low[-20:],
        signal_contexts=[dict(offset=m.start(),target=int(m[1]),context_pid=int(m[2]),context_name=m[3].decode('utf8','replace'),
                              namespace=int(m[4]),code=m[5].decode()) for m in SIGNAL.finditer(data)][-16:],
        springboard=springboard_trace(history,data),exit_stacks=list(exit_traces(data)),
        unresponsive_queues={m[1].decode():dict(offset=m.start(),queue=m[2].decode('utf8','replace').strip()) for m in QUEUE.finditer(data)})

_FORMAT = re.compile(rb'FX(?:LOG|UI)')
_FORMATTED_LINE = re.compile(rb'FX(?:LOG|UI)[^\n]*')

def _without_messages(data):
    # Projection only. Keep every byte offset in the original file. A clipped
    # header still introduces user text, even if its frame cannot be decoded.
    if b'FX' not in data:return data
    return _FORMATTED_LINE.sub(lambda m:b' '*len(m[0]),data)

def panic_positions(data,overlap=0):
    data=_without_messages(data)
    first=data.find(FIRST)
    # A previous FIRST prefix may have slid out of the overlap, leaving
    # only "panic(cpu ... caller " there. Never relabel that as a raw panic.
    raw=next((m for m in BARE.finditer(data) if m.end()>overlap),None)
    if first>=0:yield 'first',first
    if raw:yield 'raw',raw.start()

class PanicStream:
    """CDC chunk observer for the unfiltered profile, yielding absolute offsets.

    Remain inside an FXUI/FXLOG message until LF, regardless of the size of
    that message or which read contains the marker text. Do not buffer it.
    """
    def __init__(self):
        self.offset=0
        self.tail=b''
        self.blocked=False
        self.seen=set()

    def feed(self,data):
        start=0
        out=[]
        while start<len(data) and len(self.seen)<2:
            stop=data.find(b'\n',start)
            end=len(data) if stop<0 else stop
            if not self.blocked:
                old=len(self.tail)
                span=self.tail+data[start:end]
                if m:=_FORMAT.search(span):
                    span=span[:m.start()]
                    self.blocked=True
                if b'panic(cpu' in span:
                    for source,at in panic_positions(span,old):
                        if source not in self.seen:
                            self.seen.add(source)
                            out.append((source,self.offset+start-old+at))
                self.tail=b'' if self.blocked else span[-96:]
            if stop<0:break
            self.tail=b''
            self.blocked=False
            start=stop+1
        self.offset+=len(data)
        return out

    def finish(self):
        # feed also inspects an unterminated final panic immediately.
        self.tail=b''
        self.blocked=False
        return []

SCAN=re.compile(rb'PLR scan F(\d{1,10}) us=(\d{1,20}) active=([0246]) intf1=(\d{1,10}) intf2=(\d{1,10})\r?\n')
def display_rates(data):
    """Successful GOP writes and independent DSI counters on the device clock."""
    previous=None
    windows=[]
    for m in SCAN.finditer(data):
        current=tuple(map(int,m.groups()))
        f,at,mask,*counts=current
        if previous and f>previous[0] and at>previous[1] and mask==previous[2]:
            dt=at-previous[1]
            record=dict(start=previous[0],end=f,elapsed_us=dt,
                        writes_per_second=round((f-previous[0])*1000000/dt,2))
            for i,v in enumerate(counts,1):
                delta=(v-previous[2+i])&0xffffffff
                if mask&(1<<i) and 0<delta<=1+240*dt/1000000:
                    record[f'intf{i}_hz']=round(delta*1000000/dt,2)
            windows.append(record)
        previous=current
    return windows

GAUGE=re.compile(rb'PLR battery n=(\d{1,10}) soc=(100|[1-9]?\d) mV=(\d{1,5}) mA=(-?\d{1,5}) '
                 rb'dK=\d{1,5} remaining=\d{1,5} full=\d{1,5} flags=[\da-fA-F]{1,4}'
                 rb'(?: ext=([01]) chg=([01]) pmic=([01])/(\d{1,10})/(\d{1,10})mV/(\d{1,10})mA '
                 rb'ncc=(\d{1,10}) rawext=(-1|[01]))?(?=\r?\n)')
POWER_REQUEST=re.compile(rb'request_power_change fId \d+ second_external \d+ powerstate (\d+) fdisplaytype 0(?=\r?\n)')
def _gauges(result,data,start):
    # Only a completed gauge log follows updateStatus and first registration.
    # A prior sample can be stale after a failed read. Keep both offsets.
    for m in GAUGE.finditer(data):
        n,soc,mv,ma=map(int,m.groups()[:4])
        row=dict(offset=start+m.start(),sample=n,soc=soc,mv=mv,ma=ma)
        if m[5] is not None:
            names=('external','charging','pmic_valid','charge_status','pmic_mv','pmic_ma','ncc','raw_external')
            row.update(zip(names,map(int,m.groups()[4:])))
        result['last_sample']=row
        result['sample_lines']=result.get('sample_lines',0)+1
    for m in re.finditer(rb'PLR battery (?!n=)[^\r\n]{1,96}(?=\r?\n)',data):
        key='polling' if m[0].startswith(b'PLR battery polling=') else 'last_error'
        result[key]=dict(offset=start+m.start(),line=m[0].decode('ascii','replace'))

def power_trace(data):
    result={}
    _gauges(result,data,0)
    for m in POWER_REQUEST.finditer(data):
        result['display_request']=dict(offset=m.start(),state=int(m[1]))
        if int(m[1])==0:result['last_off_request']=m.start()
    if 'last_off_request' in result:
        # Count only complete responses up to the next display state request.
        start=result['last_off_request']
        end=next((m.start() for m in POWER_REQUEST.finditer(data,start+1)),len(data))
        result['full_replies_after_off']=data.count(
            b'watchdogd_process_replies returning after processing 8 replies (8 pings sent)',start,end)
    return result

_SMALL=4*1024*1024
_CHUNK=256*1024
_LINE=4096
_LONG_LINE=re.compile(rb'(?m)^[^\n]{4097}')
_RECENT=1024*1024
_MAX_RECORDS=4096
_RELEVANT=re.compile(rb'PLR(?:110)? |hello, launchd|Early boot complete|SoftwareAES|watchdog|'
                     rb'crashing service|checkin with service|unresponsive dispatch queue|request_power_change|QCOM USB|'
                     rb'^ +(?:PC |[0-9a-f]{8,16}|0 )')
_USB_LOSS=re.compile(rb'QCOM USB (?:LOSS|DRAIN)[^\r\n]{0,160}')
_MILESTONE_PATTERNS={k:re.compile(p) for k,p in MILESTONES.items()}
_OFFSET_FIELDS={'offset','task_offset','exec_offset','exit_offset','first_reply','last_reply',
                'first_action','last_action','last_off_request'}

def _watch(services,m,at):
    name=(m[1] or m[2]).decode()
    service=services.setdefault(name,dict(actions=0))
    if m[1]:
        service.setdefault('first_action',at)
        service.update(actions=service['actions']+1,last_action=at)
    else:
        service.setdefault('first_reply',at)
        service['last_reply']=at

def _panic(source,offset,head):
    head=_without_messages(head)
    head=re.split(rb'\r?\n(?:Debugger message:|PLR FIRST |panic\(cpu )',head,maxsplit=1)[0]
    record=dict(offset=offset,text=head.decode('utf8','replace').rstrip())
    if match:=WD_HEAD.match(head):
        record['watchdog_service']=match[1].decode()
        record['induced_crashes']=int(match[2])
        details=re.split(rb'\r?\nservice: ',head[match.end():],maxsplit=1)[0]
        if queue:=re.search(rb'unresponsive dispatch queue\(s\): ([^\r\n]{1,160})',details):
            record['queue_text']=queue[1].decode('utf8','replace').strip()
    return record

class _Projection:
    """Bounded view of a long capture. The on-disk stream is never edited.

    Keep full-stream milestones, panic offsets and watchdog counts independently
    of recent details. Never join two PC lines across an omitted record.
    """
    def __init__(self):
        self.records=deque()
        self.traps=_trap['TrapObserver']() if _trap else None
        self.offsets={}
        self.need=dict(_MILESTONE_PATTERNS)
        self.services={}
        self.latest={}
        self.error=None
        self.usb_loss=None
        self.gauges={}
        self.last={}
        self.panics={}
        self.tail=''
        self.used=self.evicted=self.long=self.service_drops=0

    def keep(self,start,record):
        if not record or record.startswith((b'FXLOG',b'FXUI')):return
        if self.traps:self.traps.feed(record,offset=start,damaged=not record.endswith(b'\n'))
        # Truncated interleaving on the kernel console. Preserve any kernel
        # prefix and exclude the rest from every diagnostic matcher.
        record=_without_messages(record)
        if line:=record.rstrip(b'\r\n '):
            self.tail=line[-512:].split(b'\r')[-1].decode('utf-8','replace')
        if not _RELEVANT.search(record):return
        if b'PLR battery ' in record:_gauges(self.gauges,record,start)
        if self.need:
            for key,p in tuple(self.need.items()):
                if m:=p.search(record):
                    self.offsets[key]=start+m.start()
                    del self.need[key]
        if not self.error and (m:=EARLY_ERROR.search(record)):
            self.error=dict(offset=start+m.start(),line=m[0].decode('utf8','replace'))
        for m in _USB_LOSS.finditer(record):
            self.usb_loss=dict(offset=start+m.start(),line=m[0].decode('utf8','replace'))
        for m in WATCH.finditer(record):
            name=(m[1] or m[2]).decode()
            if name not in self.services and name not in MONITORED and len(self.services)>=256:
                self.service_drops+=1
                continue
            _watch(self.services,m,start+m.start())
        for m in ACTION.finditer(record):
            if m[1]==b'exec' and m[3].decode() in TRACK:self.latest[m[3].decode()]=start+m.start()
        for m in LAST.finditer(record):
            text=m[0].decode('utf8','replace')
            self.last[text.split()[1]]=dict(offset=start+m.start(),line=text)
        # Machine-only R60 counters have their own full-stream aggregator.
        # They must not evict the legacy stack and lifecycle context.
        if record.startswith((b'PLR uilag ',b'PLR uiipc ',b'PLR uistat ',b'PLR gpuwait ',
                              b'PLR gap ',b'PLR gapstat ',b'PLR swipe ',b'PLR present ')):return
        self.records.append((start,record))
        self.used+=len(record)
        while self.used>_RECENT or len(self.records)>_MAX_RECORDS:
            self.used-=len(self.records.popleft()[1])
            self.evicted+=1

    def scan(self,f,size):
        observer=PanicStream()
        start=offset=0
        carry=b''
        dropping=False
        while offset<size:
            chunk=f.read(min(_CHUNK,size-offset))
            if not chunk:raise OSError('short XNU capture')
            self.panics.update(observer.feed(chunk))
            pos=0
            while pos<len(chunk):
                stop=chunk.find(b'\n',pos)
                end=stop+1 if stop>=0 else len(chunk)
                if not dropping:
                    if len(carry)+end-pos<=_LINE:
                        carry+=chunk[pos:end]
                    else:
                        if self.traps:
                            self.traps.feed((carry+chunk[pos:end])[:256],offset=start,damaged=True)
                        self.long+=1
                        dropping=True
                        carry=b''
                if stop>=0:
                    if not dropping:self.keep(start,carry)
                    start=offset+end
                    carry=b''
                    dropping=False
                pos=end
            offset+=len(chunk)
        if carry:self.keep(start,carry)
        self.panics.update(observer.finish())

    def report(self,f,size):
        starts=[]
        shifts=[]
        projection=bytearray()
        prev=None
        for start,record in self.records:
            if prev is None or prev!=start:
                if prev is not None:projection.extend(b'#\n')
                starts.append(len(projection))
                shifts.append(start-len(projection))
            projection.extend(record)
            prev=start+len(record)
        def absolute(value):
            return value+shifts[bisect.bisect_right(starts,value)-1]
        # Rebuild nested dictionaries without mutating shared latest_exec/run
        # objects twice, even if the same offsets occur in multiple summaries.
        def translate(obj):
            if isinstance(obj,list):return [translate(v) for v in obj]
            if not isinstance(obj,dict):return obj
            return {k:absolute(v) if k in _OFFSET_FIELDS and type(v) is int else translate(v)
                    for k,v in obj.items()}
        result=translate(_inspect_bytes(bytes(projection)))
        if self.traps:result['springboard_traps']=self.traps.report()
        result.update(bytes=size,tail=self.tail,first_offsets=self.offsets,last=self.last,latest_exec=self.latest)
        if self.error:result['first_component_error']=self.error
        if self.usb_loss:result['usb_loss_record']=self.usb_loss
        if self.gauges:result.setdefault('power',{}).update(self.gauges)
        for key in ('raw_panic','first_panic','accelerator_received_before_backboardd','up_seen_after_down'):
            result.pop(key,None)
        for source,offset in self.panics.items():
            f.seek(offset)
            head=f.read(min(size-offset,521 if source=='first' else 511))
            result[source+'_panic']=_panic(source,offset,head)
        result['projection']=dict(retained_records=len(self.records),evicted_records=self.evicted,
                                  oversized_records=self.long,watchdog_records_over_limit=self.service_drops,
                                  scope='bounded_recent_details_with_streaming_milestones_watchdog_panic')
        return _assess(result,self.services)

def inspect_xnu(path):
    if not path.exists():return {'bytes':0}
    if not stat.S_ISREG(path.lstat().st_mode):raise ValueError('expected a regular XNU capture')
    with path.open('rb') as f:
        size=os.fstat(f.fileno()).st_size
        if size<=_SMALL:
            data=f.read(size)
            if len(data)!=size:raise OSError('short XNU capture')
            # Keep the complete legacy representation for normal short runs.
            # Bound the number of materialized events even for dense inputs.
            if (data.count(b'PLR ')<=_MAX_RECORDS and data.count(b'watchdog')<=_MAX_RECORDS
                and data.count(b'crashing service')<=_MAX_RECORDS and not _LONG_LINE.search(data)):
                result=_inspect_bytes(_without_messages(data))
                if _trap:
                    observer=_trap['TrapObserver']()
                    start=0
                    for line in io.BytesIO(data):
                        observer.feed(line,offset=start,damaged=not line.endswith(b'\n'))
                        start+=len(line)
                    result['springboard_traps']=observer.report()
                return result
            del data
            f.seek(0)
        view=_Projection()
        view.scan(f,size)
        return view.report(f,size)

def _inspect_bytes(data):
    offsets={k:m.start() for k,pat in MILESTONES.items() if (m:=re.search(pat,data))}
    result=dict(bytes=len(data),first_offsets=offsets)
    if power:=power_trace(data):result['power']=power
    result['display_notes']=[m[0].decode('ascii','replace') for m in re.finditer(
        rb'PLR (?:Data display prefs rc=|swap slots=|A829 result row=|A829 frame=(?:1|16) )[^\r\n]{1,196}(?=\r?\n)',data)][:8]
    if b'PLR scan F' in data:
        result['display_windows']=display_rates(data)
        result['dpu']=[v.decode('ascii','replace') for v in
                       re.findall(rb'PLR DPU [^\r\n]{1,144}',data)[:5]]
    result['application_scan']=[dict(offset=m.start(),line=m[0].decode('utf8','replace'))
                                for m in LS_SCAN.finditer(data)]
    result['cs_reads']=[dict(offset=m.start(),sec=int(m[1]),calls=int(m[2]),mib=int(m[3]),ready=int(m[4]))
                        for m in CSREAD.finditer(data)]
    if m:=EARLY_ERROR.search(data):
        result['first_component_error']=dict(offset=m.start(),line=m[0].decode('utf8','replace'))
    # Preserve the last line even if the device stopped without a newline.
    tail=data.rstrip(b'\r\n')[-512:]
    result['tail']=tail.replace(b'\r',b'\n').split(b'\n')[-1].decode('utf-8','replace')
    for loss in _USB_LOSS.finditer(data):
        result['usb_loss_record']=dict(offset=loss.start(),line=loss[0].decode('utf8','replace'))
    # Keep both forms. The direct message can arrive after a different raw panic.
    for source,offset in panic_positions(data):
        head=data[offset:offset+(521 if source=='first' else 511)]
        result[source+'_panic']=_panic(source,offset,head)
    last={}
    for m in LAST.finditer(data):
        text=m[0].decode('utf8','replace')
        fields=text.split()
        name=fields[1]
        last[name]=dict(offset=m.start(),line=text)
    result['last']=last
    result.update(service_trace(data))
    services={}
    for m in WATCH.finditer(data):
        _watch(services,m,m.start())
    return _assess(result,services)

def _assess(result,services):
    offsets=result['first_offsets']
    if 'accelerator' in offsets and 'backboardd_exec' in offsets:
        result['accelerator_received_before_backboardd']=offsets['accelerator']<offsets['backboardd_exec']
    if 'down' in offsets:
        result['up_seen_after_down']=offsets.get('up',-1)>offsets['down']
    # watchdogd reports service names, not PIDs. A reply received before
    # the latest exec does not establish health after a relaunch.
    for name in MONITORED:
        start=result['latest_exec'].get(name)
        if start is not None:
            service=services.setdefault(name,dict(actions=0))
            service['reply_seen_since_latest_exec']=service.get('last_reply',-1)>start
    result['watchdog']={k:v for k,v in services.items() if v['actions'] or k in MONITORED}
    result['no_observed_reply_after_action']=[k for k,v in services.items() if v.get('last_action',-1)>v.get('last_reply',-1)]
    # Describe the gap in the capture only. CDC can drop individual lines.
    if 'retire' in offsets:
        gap=('input-driver' if 'input_driver' not in offsets else
             'sensor-contact' if 'sensor' not in offsets else
             'hid-down' if 'down' not in offsets else
             'hid-up' if not result['up_seen_after_down'] else 'visible-interaction')
    elif 'copy' in offsets:gap='queue-retirement'
    elif 'backboardd_exec' in offsets:
        gap='cpu-copy' if services.get('backboardd',{}).get('reply_seen_since_latest_exec') else 'backboardd-reply'
    elif 'launchd' in offsets:
        gap=('backboardd-exec' if 'launchd_hello' in offsets or 'early_boot' in offsets or 'springboard_exec' in offsets
             else 'launchd-hello' if 'shared_cache' in offsets else 'dyld-cache')
    elif 'data' in offsets:gap='launchd'
    elif 'root' in offsets:gap='ram-data'
    elif 'arm_init' in offsets:gap='root-mount'
    else:gap=None
    sb=result['springboard']
    panic=result.get('first_panic') or result.get('raw_panic') or {}
    if panic.get('watchdog_service')=='SpringBoard' or (sb['sigabrt'] and
        ('exit_offset' in (sb['latest_exec'] or {}) or
         not services.get('SpringBoard',{}).get('reply_seen_since_latest_exec'))):
        gap='springboard-reply'
    result['next_unconfirmed']=gap
    return result

def _metadata_bytes(path):
    info=path.lstat()
    if not stat.S_ISREG(info.st_mode) or info.st_size>8*1024**2:
        raise ValueError('invalid boot metadata file')
    with path.open('rb') as f:
        data=f.read(info.st_size+1)
    if len(data)!=info.st_size:raise ValueError('boot metadata changed while reading')
    return data

@functools.lru_cache(maxsize=1)
def cache_catalog():
    path=Path(__file__).resolve().parent/'evidence/rehearsal-44/text-ranges.json'
    data=_metadata_bytes(path)
    if hashlib.sha256(data).hexdigest()!='7e847bf160ea46aece72c6a2427c7ab1ee321d26025c4d4610c20d746286ee48':
        raise ValueError('22G100 text range index mismatch')
    catalog=json.loads(data)
    return catalog,[r[0] for r in catalog['ranges']]

def annotate_frames(x,folder,state):
    traps=x.get('springboard_traps',{})
    if not (x.get('exit_stacks') or x.get('latest_samples') or x.get('last_task') or traps.get('samples')):return
    # Keep the live collector independent of the IPSW, symbol tools and image
    # metadata. A missing or stale optional table leaves the raw frames intact.
    if folder.name!=state['requested_nonce'] or not re.fullmatch('[0-9a-f]{16}',folder.name):return
    info=json.loads(_metadata_bytes(Path(__file__).resolve().parent/'out'/folder.name/'boot.json'))
    if (info['donor'],info['build'],info['image_sha256'])!=('D74AP','22G100',state['image']):return
    catalog,bases=cache_catalog()
    if _trap and traps.get('samples'):_trap['annotate'](traps,catalog,bases)
    def label(token,slide=0):
        pc=int(token,16)-slide
        i=bisect.bisect_right(bases,pc)-1
        if i<0:return None
        base,end,name=catalog['ranges'][i]
        return f'{name}+{pc-base:#x}' if pc<end and not pc%4 else None
    # plr_print_exit logs live addresses. PlrBootSample.image_pc has
    # already removed its own slide. Never reuse a different task's slide.
    x['text_catalog']=catalog['cache_sha256']
    for row in x['exit_stacks']:
        slide=int(row['cache_slide'],16)
        if not slide%4096 and slide<=catalog['max_slide']:
            row['images']=[label(v,slide) if v else None for v in row['addresses']]
            # For a non-returning call, LR may equal the next function's
            # first instruction. Keep raw PCs and identify call sites separately.
            row['call_sites']=[hex(int(v,16)-slide-(4 if i else 0)) if v and row['images'][i] else None
                               for i,v in enumerate(row['addresses'])]
            if row['name']=='SpringBoard' and row['signal']==6:
                # Verified on the original 22G100 UIKitCore. Never infer this
                # cause from a different PID's CREATE2 event or an active sample.
                if '0x185a32f94' in row['call_sites'][1:]:
                    row['uikit_work_interval_throw']=True
                if '0x18013fbf4' in row['call_sites'][1:]:
                    row['objc_termination_path']=True
                if ('0x1d88906e4' in row['call_sites'][1:] and
                    any(note['pid']==row['pid'] and note['source']=='CF' and
                        'removeObject:]: object cannot be nil' in note['text']
                        for note in x['springboard']['notes'])):
                    row['nil_system_app_info']=True
                if ('0x25310ba18' in row['call_sites'][1:] and
                    any(note['pid']==row['pid'] and note['source']=='CF' and
                        'addObject:]: object cannot be nil' in note['text']
                        for note in x['springboard']['notes'])):
                    row['nil_container_bundle_id']=True
    for row in x['latest_samples'].values():
        row['images']=[label(v) for v in row['line'].split('err=0 ',1)[1].split()]
    for row in x['last_task'].values():
        if not row['superseded'] and (m:=re.search(r' pc=([0-9a-f]+) lr=([0-9a-f]+)$',row['line'])):
            row['pc_image'],row['lr_image']=map(label,m.groups())

def wire_tail(path):
    if not path.exists():return {}
    with path.open('rb') as f:
        f.seek(max(0,f.seek(0,2)-16384))
        lines=f.read(16384).splitlines()
    out={}
    for line in lines:
        try:r=json.loads(line)
        except (ValueError,UnicodeError):continue  # a partial line after a host interruption
        event=r['event']
        if event in ('closed','device_rx','request','tx_start','tx_return','fault','end_receipt','stage'):
            out[event]=r
    return out

def snapshot(folder,state):
    events={k:v for _,k,v in state['events']}
    capture=events.get('xnu_capture',{})
    xnu=inspect_xnu(folder/'xnu.log')
    try:annotate_frames(xnu,folder,state)
    except (OSError,ValueError,KeyError,IndexError,TypeError) as exc:xnu['catalog_error']=str(exc)[:128]
    result='in-progress'
    if 'first_panic' in xnu or 'raw_panic' in xnu:result='panic-observed'
    elif 'failure' in events:result='failed'
    elif capture.get('state')=='collector-error':result='collector-error'
    elif capture.get('state') in ('no-device','no-callout','ambiguous-callout','disconnected','size-limit','disk-limit','time-limit'):
        result='capture-ended' if xnu['bytes'] else 'no-xnu-bytes'
    return dict(simulation=(folder/'SIMULATION.txt').is_file(),boot_id=state['requested_nonce'],image=state['image'],phase=state['phase'],
                updated=datetime.datetime.now().astimezone().isoformat(),outcome=result,
                desktop_confirmed=None,volume=events.get('volume_receiver'),post_receipt_error=events.get('post_receipt_error'),failure=events.get('failure'),
                first_firmware_error=next((v for _,k,v in state['events'] if k=='stage' and int(v['id'],16)>=0xe0),None),
                last_firmware=events.get('stage'),last_request=events.get('last_request'),
                usb=wire_tail(folder/'usb-transfer.jsonl'),capture=capture,xnu=xnu,
                sources=[p.name for p in (folder/state['log'],folder/'usb-transfer.jsonl',folder/'firmware.log',
                       folder/'dxe.jsonl',folder/'progress.jsonl',folder/'xnu-usb.json',
                       folder/'xnu.log',folder/'xnu-rx.jsonl',folder/'live.log',folder/'worker-once.err') if p.is_file()])

def brief(r):
    x=r['xnu']
    labels={'in-progress':'采集中','no-xnu-bytes':'未收到内核日志','collector-error':'串口采集出错',
            'capture-ended':'本次采集已结束','panic-observed':'收到内核 panic','failed':'引导或传卷流程失败'}
    lines=[('离线模拟 · ' if r['simulation'] else '')+r['boot_id']+'  '+r['updated'],
           labels[r['outcome']]+'  '+r['phase']+'  桌面交互未确认']
    for key in ('failure','post_receipt_error'):
        if r[key]:lines.append(key+'  '+json.dumps(r[key],ensure_ascii=False))
    error=r['first_firmware_error']
    if error:
        lines.append('首条固件失败  '+error['id']+'  '+error['status']+'  '+' '.join(error['values']))
    if r['last_firmware'] and r['last_firmware']!=error:
        last=r['last_firmware']
        lines.append('最后固件阶段  '+last['id']+'  '+last['status']+'  '+' '.join(last['values']))
    wire=r['usb']
    if r['volume']:
        lines.append(f"PLR18END  已确认 {r['volume']['bytes']:,} 字节  {r['volume']['blocks']} 块")
    elif 'request' in wire:
        t=wire['request']
        lines.append(f"末次请求 V{t['slot']:02} 偏移 {t['offset']} 长度 {t['size']}  未收到有效整卷回执")
    if 'closed' in wire:
        c=wire['closed']
        lines.append(f"电脑写出 {c['sent']:,} 字节  接收端确认 {c['device_bytes']:,} 字节  {c['device_blocks']} 块")
    if r['capture']:
        lines.append(f"串口 {r['capture']['state']}  xnu.log {x['bytes']:,} 字节")
        if r['capture']['state']=='disk-limit':
            lines.append('电脑可用空间达到 2 GiB 保留阈值，已停止本轮采集')
        for field,label in (('last_byte','Mac 最后收件'),('end_reason','读取结束'),('timing_error','收件时间索引错误')):
            if field in r['capture']:lines.append(label+'  '+r['capture'][field])
        if 'error' in r['capture']:lines.append(r['capture']['error'])
    if view:=x.get('projection'):
        lines.append(f"进程与栈详情只覆盖最近 {view['retained_records']} 条相关记录，已移出 {view['evicted_records']} 条。"
                     f"诊断跳过超长记录 {view['oversized_records']} 条，看门狗超限记录 {view['watchdog_records_over_limit']} 条。原始日志保留。")
    panic=x.get('first_panic') or x.get('raw_panic')
    if panic:lines.append(f"首报原文偏移 {panic['offset']}  "+panic['text'].splitlines()[0])
    if panic and 'watchdog_service' in panic:
        lines.append(f"首报点名  {panic['watchdog_service']}  看门狗报告诱发崩溃 {panic['induced_crashes']} 次")
        if 'queue_text' in panic:lines.append('首报队列原文  '+panic['queue_text'])
    sb=x.get('springboard',{})
    if sb.get('first_abort'):
        first=sb['first_abort']
        lines.append(f"SpringBoard  启动 {sb['execs']} 次  配对退出 {sb['paired_exits']} 次  SIGABRT {sb['sigabrt']} 次  首次 PID {first['pid']} 偏移 {first['exit_offset']}")
        if run:=sb.get('latest_exec'):
            tail=(f"信号 {run['signal']}" if 'signal' in run else
                  f"退出码 {run['exit_code']}" if 'exit_code' in run else
                  '有退出请求，状态不完整' if 'exit_offset' in run else '尚未收到退出请求')
            lines.append(f"最近启动  SpringBoard PID {run['pid']}  "+tail)
    for v in sb.get('notes',()):
        lines.append(f"异常摘要  PID {v['pid']} {v['source']}[{v['slot']}]  "+v['text']+('（截断）' if v['truncated'] else ''))
    for v in sb.get('note_status',()):
        got=sum(n['pid']==v['pid'] for n in sb['notes'])
        lines.append(f"异常摘要  PID {v['pid']}  可读掩码 {v['read_mask']}  收到 {got}/{v['messages']} 条")
    for v in sb.get('work_intervals',()):
        lines.append(f"SpringBoard 调度区间  PID {v['pid']}  {v['stage']} flags={v['flags']} errno={v['errno']} kr={v['kr']} app={int(v['app'])}")
    for event in x.get('application_scan',()):
        lines.append(f"应用扫描  偏移 {event['offset']}  {event['line']}")
    if 'usb_loss_record' in x:lines.append(x['usb_loss_record']['line'])
    if x.get('cs_reads') and 'shared_cache' not in x['first_offsets']:
        for s in x['cs_reads'][-2:]:
            lines.append(f"+{s['sec']}s  PID 1 调用 {s['calls']}  签名页累计请求 {s['mib']} MiB  已就绪 {s['ready']} 项")
    if x.get('next_unconfirmed'):
        names={'root-mount':'根卷挂载','ram-data':'Data 挂载','launchd':'launchd 启动','backboardd-exec':'backboardd 启动',
               'dyld-cache':'PID 1 共享缓存映射','launchd-hello':'launchd 用户态启动消息',
               'springboard-reply':'SpringBoard 稳定运行并向看门狗报到',
               'backboardd-reply':'最近一次 backboardd 启动后的看门狗应答','cpu-copy':'首帧拷贝','queue-retirement':'首帧退队',
               'input-driver':'触控驱动接入','sensor-contact':'传感器接触','hid-down':'HID 按下','hid-up':'HID 松开','visible-interaction':'屏幕交互'}
        lines.append('待确认  '+names[x['next_unconfirmed']]+'（日志缺项不能单独定因）')
    problem=x.get('first_component_error')
    if problem:lines.append(f"首条组件异常  偏移 {problem['offset']}  "+problem['line'])
    unseen=x.get('no_observed_reply_after_action')
    if unseen:lines.append('尝试处置后尚未看到成功应答  '+'、'.join(unseen))
    for name in MONITORED:
        v=x.get('watchdog',{}).get(name)
        if not v:continue
        parts=[name, f"尝试处置 {v['actions']} 次"]
        if v['actions']:parts.append(f"首次处置偏移 {v['first_action']}")
        if v['actions'] and v.get('last_reply',-1)>v['last_action']:
            parts.append(f"处置后应答偏移 {v['last_reply']}")
        if 'reply_seen_since_latest_exec' in v:
            parts.append('最近 exec 后'+('看到应答' if v['reply_seen_since_latest_exec'] else '未见应答'))
        queue=x['unresponsive_queues'].get(name)
        if queue:parts.append(f"曾失联 {queue['queue']}（偏移 {queue['offset']}）")
        lines.append('  '.join(parts))
    for record in x.get('exit_stacks',[]):
        line=f"退出栈  {record['name']} PID {record['pid']}  偏移 {record['offset']}"
        if 'expected' in record:
            n=record['expected']
            line+=f"  收到 {n-len(record['missing_indices'])}/{n} 帧  展开错误 {record['unwind_error']}"
            if record['truncated']:line+='  栈未到底'
            if record['missing_indices']:line+=f"  缺帧 {record['missing_indices']}"
        lines.append(line)
        if record.get('uikit_work_interval_throw'):
            lines.append('  退出栈命中 UIKitCore 抛出 Failed to create work interval 的调用点 0x185a32f94')
        if record.get('objc_termination_path'):
            lines.append('  退出栈经过 Objective-C 未捕获异常处理分支')
        if record.get('nil_system_app_info'):
            lines.append('  重现第 45 轮异常，SBApplicationController 的 _systemAppInfo 为空，调用点 0x1d88906e4')
        if any(record.get('images',())):lines.append('  '+' → '.join(v or '?' for v in record['images']))
        if record.get('nil_container_bundle_id'):
            lines.append('  LockedContentServices 将空的 containerBundleIdentifier 加入集合')
    power=x.get('power',{})
    if 'polling' in power:lines.append(power['polling']['line'])
    sample=power.get('last_sample')
    if sample:
        lines.append(f"电量计最近一次有效读数  第 {sample['sample']} 次  {sample['soc']}%  {sample['mv']} mV  {sample['ma']} mA")
    if error:=power.get('last_error'):
        status='后续已有有效读数' if sample and sample['offset']>error['offset'] else '之后未见有效读数'
        lines.append(f"{error['line']}  {status}")
    if 'display_request' in power:
        lines.append(f"末次内屏电源请求  powerstate {power['display_request']['state']}")
    if 'last_off_request' in power:
        lines.append(f"末次请求息屏后至下一请求或日志末尾  看门狗收到 {power['full_replies_after_off']} 轮 8/8 应答")
    lines.extend(v for v in x.get('display_notes',()) if v!=x.get('last',{}).get('A829',{}).get('line'))
    lines.extend(x.get('dpu',()))
    for w in x.get('display_windows',())[-3:]:
        rates='  '.join(f'INTF{i} {w[f"intf{i}_hz"]} Hz' for i in (1,2) if f'intf{i}_hz' in w)
        lines.append(f"F{w['start']}–{w['end']}  每秒完成写屏 {w['writes_per_second']} 次  "+(rates or '无有效硬件刷新计数'))
    for k in ('IOAcceleratorES','progress','panel','copy','A829','SMP','touch','time','lsgroup','first','exit','SpringBoard','SIGKILL','S3910'):
        if k in x.get('last',{}):lines.append(x['last'][k]['line'])
    if x.get('first_offsets'):lines.append('已收到  '+'  '.join(sorted(x['first_offsets'],key=x['first_offsets'].get)))
    if x.get('tail'):lines.append('最后收到的文字  '+x['tail'])
    lines.append('原始文件  '+'  '.join(r['sources']))
    return '\n'.join(lines)+'\n'

def publish(folder,state):
    report=snapshot(folder,state)
    target=folder/'boot-result.json'
    tmp=target.with_suffix('.tmp')
    tmp.write_text(json.dumps(report,indent=2,ensure_ascii=False)+'\n')
    tmp.replace(target)
    target=folder/'boot-summary.txt'
    tmp=target.with_suffix('.txt.tmp')
    tmp.write_text(brief(report))
    tmp.replace(target)
    return report['outcome']

if __name__=='__main__':
    # Also works after a killed worker. Do not edit the archived directory.
    folder=Path(sys.argv[1])
    log=max(folder.glob('roundtrip-*.json'),key=lambda f:f.stat().st_mtime_ns)
    state=json.loads(_metadata_bytes(log))
    state.setdefault('phase','archived')
    state['log']=log.name
    stats=folder/'xnu-usb.json'
    if stats.is_file():state['events'].append([None,'xnu_capture',json.loads(_metadata_bytes(stats))])
    print(json.dumps(snapshot(folder,state),indent=2,ensure_ascii=False))
