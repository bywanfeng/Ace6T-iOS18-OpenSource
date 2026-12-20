"""Read only the Mac HS01 root port used for PLR110. No device opens.

libusb cannot report a connect that failed before the OS created the device.
Use changes in IORegistry statistics during bring-up, plus a bounded extract
of the kernel's port log. Only the matched local profile keeps raw lines.
"""
from pathlib import Path
import datetime as dt
import json, os, plistlib, re, subprocess, time

LOCATION=0x14100000
KEYS=('Connect','AddressFailure','EnumerationFailure','OverCurrent')

def sample():
    raw=subprocess.check_output(['/usr/sbin/ioreg','-a','-r','-n','HS01','-d','1','-l'],
                                timeout=.4,stderr=subprocess.DEVNULL)
    item,=[item for item in plistlib.loads(raw) if item.get('locationID')==LOCATION]
    stats=item['port-statistics']
    return dict(status=int(item['port-status']),**{k:int(stats['kPortStat'+k+'Count']) for k in KEYS})

class Port:
    """Best effort before or after the transfer. Never delay block I/O."""
    def __init__(self,window=60):
        self.last=self.baseline=None
        self.start=self.next=time.monotonic()
        self.window=window
        self.failures=0
    def observe(self,note):
        now=time.monotonic()
        if now<self.next or now-self.start>self.window:return
        self.next=now+.12
        try:
            cur=sample()
        except (OSError,subprocess.SubprocessError,KeyError,TypeError,ValueError,plistlib.InvalidFileException) as e:
            # IORegistry can be busy while XHCI waits for an address. One
            # timeout used to disable all later statistics for this boot.
            self.failures+=1
            if self.failures in (1,5,20):
                note('hs01_sample_gap',dict(reason=type(e).__name__,count=self.failures))
            self.next=time.monotonic()+.25
            return
        if self.failures:
            note('hs01_sample_resumed',dict(missed=self.failures))
            self.failures=0
        if cur==self.last:return
        if self.baseline is None:self.baseline=cur
        self.last=cur
        delta={k:cur[k]-self.baseline[k] for k in KEYS}
        note('hs01',dict(status=hex(cur['status']),delta=delta))

def kernel_log(folder):
    """Restrict attribution to the port after fastboot disconnected.

    A failed createDevice has no hardware identity. Keep it a port event.
    """
    folder=Path(folder)
    sub=json.loads((folder/'submitted.json').read_text())
    state=json.loads((folder/sub['log']).read_text())
    if not folder.name==sub['requested_nonce']==state['requested_nonce'] or sub['image']!=state['image']:
        raise ValueError('wrong capture')
    sent,=[dt.datetime.fromisoformat(d) for d,k,v in state['events'] if k=='temporary_boot' and v['rc']==0]
    # The live log and JSON are stamped consecutively. Use the former for
    # consistency with the USB console, only when they agree to within 10 ms.
    stamps=re.findall(r'^(\d\d:\d\d:\d\d\.\d{3}) +BOOT +临时镜像提交 rc=0 ',(folder/'live.log').read_text(),re.M)
    if len(stamps)==1:
        live=dt.datetime.combine(sent.date(),dt.time.fromisoformat(stamps[0]),sent.tzinfo)
        if abs((live-sent).total_seconds())<=.010:sent=live
    start=sent.astimezone()
    fmt='%Y-%m-%d %H:%M:%S'
    cmd=['/usr/bin/log','show','--style','compact','--info','--start',start.strftime(fmt),
         '--end',(start+dt.timedelta(seconds=45)).strftime(fmt),'--predicate',
         'process == "kernel" AND eventMessage CONTAINS[c] "HS01@14100000"']
    rows=subprocess.check_output(cmd,text=True,timeout=15,stderr=subprocess.DEVNULL)
    output=[]
    for line in rows.splitlines():
        if 'HS01@14100000: AppleUSBHostPort::' not in line:continue
        at=dt.datetime.fromisoformat(line[:23]).astimezone()
        elapsed=round((at-start).total_seconds()*1000)
        if elapsed<0:continue
        if not output:
            if 'destroying 0x18d1/d00d/' not in line:continue
            event={'event':'fastboot_disconnect'}
        elif err:=re.search(r'createDevice: failed to create device \((0x[\da-fA-F]+)\)',line):
            event={'event':'create_failed','error':err[1]}
        elif dev:=re.search(r'enumerated (0x[\da-fA-F]{4}/[\da-fA-F]{4})/',line):
            event={'event':'enumerated','vid_pid':dev[1]}
        else:continue
        output.append(dict(ms=elapsed,**event))
        if event['event']=='enumerated':break
    if not output:raise ValueError('no HS01 fastboot disconnect, unassigned')
    data=dict(boot_id=folder.name,source='macOS kernel AppleUSBHostPort, HS01@14100000',
              origin=sent.isoformat(),host_log=sub['log'],events=output)
    with (folder/'hs01.json').open('x') as f:json.dump(data,f,indent=2);f.write('\n')
    return output

def handoff_events(state,lines):
    """HS01 observations relative to the verified receipt, not XNU milestones."""
    receiver=[v for _,k,v in state['events'] if k=='receiver']
    receipts=[t for t,k,v in state['events'] if k=='volume_receiver' and v.get('receiver_digest_check')]
    if len(receiver)!=1 or (receiver[0].get('bus'),receiver[0].get('port'))!=(20,4) or len(receipts)!=1:
        return []
    origin=dt.datetime.fromisoformat(receipts[0])
    events=[]
    for line in lines:
        if 'HS01@14100000: AppleUSBHostPort::' not in line:continue
        at=dt.datetime.fromisoformat(line[:23]).astimezone()
        if at<origin:continue
        dev=re.search(r'\b(destroying|enumerated) (0x[0-9a-fA-F]{4}/[0-9a-fA-F]{4})/',line)
        if dev:event=dict(action=dev[1],vid_pid=dev[2])
        elif 'createDevice: failed to create device' in line:event=dict(action='create_failed')
        else:continue
        events.append(dict(ms_since_receipt=round((at-origin).total_seconds()*1000),**event))
    return events

def connection_log(folder):
    """Include the controller thread, which has no port name in its messages.

    The macOS compact log stamps the command ring timeout, result, setAddress
    and createDevice with one thread ID and millisecond. Only bind matching
    groups. Keep the unparsed port records alongside the decoded records.
    """
    folder=Path(folder)
    hs=json.loads((folder/'hs01.json').read_text())
    sub=json.loads((folder/'submitted.json').read_text())
    state=json.loads((folder/sub['log']).read_text())
    if not hs['boot_id']==folder.name==state['requested_nonce']==sub['requested_nonce'] or \
       sub['log']!=hs['host_log'] or state['image']!=sub['image']:
        raise ValueError('wrong USB session')
    start=dt.datetime.fromisoformat(hs['origin']).astimezone()
    sent,=[dt.datetime.fromisoformat(at) for at,k,v in state['events'] if k=='temporary_boot' and v['rc']==0]
    if abs((start-sent).total_seconds())>.01:raise ValueError('clock mismatch')
    begin=dt.datetime.fromisoformat(sub['when']).astimezone()
    end=start+dt.timedelta(seconds=45)
    if hs['events'][-1]['event']=='enumerated' and hs['events'][-1]['vid_pid']!='0x1209/0001':
        end=start+dt.timedelta(milliseconds=hs['events'][-1]['ms']+50)
    elif any(k=='receiver' for _,k,_ in state['events']):
        # A later unlock can be hours later. Do not include unrelated HS01 use.
        cutoff=next((t for t,k,v in state['events'] if k=='android_confirmed' and v),state['events'][-1][0])
        end=dt.datetime.fromisoformat(cutoff).astimezone()
    if not 0<=(start-begin).total_seconds()<60 or end<=start:raise ValueError('bad USB window')
    fmt='%Y-%m-%d %H:%M:%S'
    cmd=['/usr/bin/log','show','--style','compact','--info','--debug','--start',begin.strftime(fmt),
         '--end',(end+dt.timedelta(seconds=1)).strftime(fmt),'--predicate',
         'process == "kernel" AND (subsystem BEGINSWITH "com.apple.usb" OR senderImagePath CONTAINS[c] "AppleUSB" OR senderImagePath CONTAINS[c] "IOUSB" OR eventMessage CONTAINS[c] "xHCI")']
    raw=subprocess.check_output(cmd,text=True,timeout=32,stderr=subprocess.DEVNULL)
    lines=[]
    scope=set()
    for line in raw.splitlines():
        m=re.match(r'(.{23}) \S+\s+kernel\[0:([0-9a-fA-F]+)\] ',line)
        if not m:continue
        t=dt.datetime.fromisoformat(m[1]).astimezone()
        if not begin<=t<=end:continue
        ms=round((t-start).total_seconds()*1000)
        key=(ms,m[2])
        if '@14100000' in line:scope.add(key)
        lines.append((key,line))
    import xnuusb
    local=xnuusb.local_ui_profile(folder)
    data=[];groups={}
    for key,line in lines:
        if key not in scope:continue
        if not local:
            line=re.sub(r'(0x[0-9a-fA-F]{4}/[0-9a-fA-F]{4}/)\S+',r'\1[redacted]',line)
            line=re.sub(r'(?i)(SN:|serial(?: number)?[=: ]+)[0-9A-Za-z._-]+',r'\1[redacted]',line)
        data.append(line)
        groups.setdefault(key,[]).append(line)
    if not any('destroying 0x18d1/d00d/' in s for s in data):raise ValueError('missing disconnect')
    result=[]
    for (ms,tid),rows in groups.items():
        if not any('HS01@14100000: AppleUSBHostPort::createDevice: failed' in s for s in rows):continue
        addresses=[int(m[1]) for s in rows if (m:=re.search(r'::setAddress: completed with result code (\d+)',s))]
        timeouts=[m for s in rows if (m:=re.search(r'::executeCommand: command\[(\d+)\] 0x\w+ \w+ ([0-9a-fA-F]{8}) timeout after (\d+)ms',s))]
        rec=dict(ms=ms,thread=tid,host_result='createDevice failed')
        if len(addresses)==len(timeouts)==1:
            m=timeouts[0]
            word=int(m[2],16)
            if (word>>10)&63==11:
                rec.update(command='Address Device',ring_index=int(m[1]),slot_id=word>>24,
                           block_set_address=bool(word&512),timeout_ms=int(m[3]),result_code=addresses[0])
        result.append(rec)
    info=dict(boot_id=folder.name,origin=start.isoformat(),begin=begin.isoformat(),end=end.isoformat(),
              scope='macOS unified log, HS01 or same timestamp and kernel thread',
              serial_numbers_removed=not local,packet_capture=False,
              events=result,lines=len(data),after_volume_receipt=handoff_events(state,data))
    with (folder/'usb-host.log').open('x') as f:f.write('\n'.join(data)+'\n')
    with (folder/'usb-host.json').open('x') as f:json.dump(info,f,indent=2);f.write('\n')
    return result

def finish(folder,state,note):
    """Same collection path for immediate and manual returns, once per file."""
    if not any(k=='temporary_boot' and v.get('rc')==0 for _,k,v in state['events']):return
    if not any(k=='android_confirmed' and v for _,k,v in state['events']):return
    if folder.name!=state['requested_nonce']:raise ValueError('different recovery boot')
    try:
        if not (folder/'hs01.json').exists():
            note('hs01_kernel',kernel_log(folder))
        if not (folder/'usb-host.json').exists():
            note('xhci',connection_log(folder))
            events=json.loads((folder/'usb-host.json').read_text())['after_volume_receipt']
            if events:note('after_volume_receipt',events)
    except (OSError,ValueError,KeyError,subprocess.SubprocessError) as e:
        note('hs01_log_unavailable',type(e).__name__)

if __name__=='__main__':
    import sys
    os.umask(0o077)
    for name in sys.argv[1:]:
        if not re.fullmatch('[0-9a-f]{16}',name):raise SystemExit('expected a submitted BOOT ID')
        print(name,kernel_log(Path(__file__).resolve().parent/'out'/name),flush=True)
