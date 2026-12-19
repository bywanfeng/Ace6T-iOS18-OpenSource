"""macOS receive-only XNU CDC adapter for the existing PLR18USB boot worker.
Derived from QcomXnuUsbDebug/scripts/collect-xnu-usb.py at de6d7548 (MIT).
This module has no dependency on ADB and sends no data or control commands.
"""
import datetime, errno, fcntl, json, os, plistlib, re, select, struct, subprocess, termios, time, tty
import bootlog, bootresult

def now():
    return datetime.datetime.now().astimezone().isoformat(timespec='milliseconds')

def walk(tree):
    if isinstance(tree,list):
        for item in tree:
            yield from walk(item)
    elif isinstance(tree,dict):
        yield tree
        yield from walk(tree.get('IORegistryEntryChildren',[]))

def ports(tree):
    paths=set()
    seen=False
    for device in walk(tree):
        if (device.get('idVendor'),device.get('idProduct'),device.get('USB Serial Number')) != (0x1209,0x316d,'PLR110XNU'):
            continue
        seen=True
        for child in walk(device):
            path=child.get('IOCalloutDevice','')
            if isinstance(path,str) and re.fullmatch('/dev/cu[.]usbmodem[A-Za-z0-9._-]+',path):
                paths.add(path)
    return seen,paths

def serial_port():
    p=subprocess.run(['/usr/sbin/ioreg','-a','-l','-r','-c','IOUSBHostDevice'],
                     capture_output=True,timeout=5,check=True)
    return ports(plistlib.loads(p.stdout))

def prepare(fd):
    # Never use tty.setraw's default TCSAFLUSH here. It discards early bytes.
    tty.setraw(fd,termios.TCSANOW)
    attrs=termios.tcgetattr(fd)
    attrs[2]|=termios.CLOCAL|termios.CREAD
    termios.tcsetattr(fd,termios.TCSANOW,attrs)
    if hasattr(termios,'TIOCMBIS') and hasattr(termios,'TIOCM_DTR'):
        try:
            fcntl.ioctl(fd,termios.TIOCMBIS,struct.pack('i',termios.TIOCM_DTR))
        except OSError as exc:
            if exc.errno not in (errno.ENOTTY,errno.EINVAL,errno.ENOTSUP):raise

def receive(fd,folder,stats,update,seconds=None):
    if seconds is None:
        seconds=int(os.environ.get('PLR_XNU_SECONDS','2400'))
    limit=time.monotonic()+seconds
    view=bootlog.Serial(folder)
    raw=os.open(folder/'xnu.log',os.O_EXCL|os.O_CREAT|os.O_WRONLY|os.O_NOFOLLOW,0o600)
    tail=b''
    next_report=time.monotonic()+3
    reported=0
    # Keep local receive times by byte range, even for interleaved or
    # unterminated lines. Timestamp before formatting anything for the UI.
    # Losing this secondary index must not terminate the CDC reader.
    timing=None
    previous_ns=None
    try:
        with os.fdopen(raw,'wb',buffering=0) as sink:
            try:timing=(folder/'xnu-rx.jsonl').open('x',buffering=1)
            except OSError as ex:stats['timing_error']=str(ex)
            while time.monotonic()<limit:
                if not select.select([fd],[],[],0.5)[0]:
                    if stats['bytes'] and time.monotonic()>=next_report:
                        if stats['bytes']!=reported:
                            update('receiving')
                            reported=stats['bytes']
                        next_report=time.monotonic()+3
                    continue
                try:
                    data=os.read(fd,65536)
                except BlockingIOError:continue
                except OSError as ex:
                    if ex.errno in (errno.EIO,errno.ENXIO,errno.ENODEV):
                        stats['end_reason']=errno.errorcode[ex.errno]
                        return 'disconnected'
                    raise
                if not data:
                    stats['end_reason']='EOF'
                    return 'disconnected'
                received_ns=time.monotonic_ns()
                stamp=now()
                if sink.write(data)!=len(data):raise IOError('short XNU log write')
                if timing is not None and 'timing_error' not in stats:
                    try:
                        timing.write(json.dumps(dict(offset=stats['bytes'],size=len(data),received=stamp,
                                                   monotonic_ns=received_ns),separators=(',',':'))+'\n')
                    except OSError as ex:stats['timing_error']=str(ex)
                if previous_ns is not None:
                    gap=received_ns-previous_ns
                    if gap>stats.get('max_gap_ns',0):
                        stats.update(max_gap_ns=gap,after_gap_offset=stats['bytes'])
                previous_ns=received_ns
                stats['last_byte']=stamp
                stats['bytes']+=len(data)
                if 'first_byte' not in stats:
                    stats['first_byte']=stamp
                    update('receiving')
                span=tail+data
                report=time.monotonic()>=next_report
                if not stats['banner'] and b'PLR XNU USB CDC ACM v1' in span:
                    stats['banner']=True
                    report=True
                # A panic may end mid-line. The raw file is authoritative.
                # Publish its byte offset even if the marker crossed CDC reads.
                for source,start in bootresult.panic_positions(span,len(tail)):
                    key=source+'_panic_offset'
                    if key not in stats:
                        offset=stats['bytes']-len(span)+start
                        stats[key]=offset
                        if source=='first' or 'panic_offset' not in stats:
                            stats['panic_offset']=offset
                        report=True
                if report:
                    next_report=time.monotonic()+3
                    update('receiving')
                    reported=stats['bytes']
                tail=span[-48:]
                view.record(data,'XNU')
                if stats['bytes']>=64*1024*1024:return 'size-limit'
            return 'time-limit'
    finally:
        if timing is not None:
            try:timing.close()
            except OSError as ex:stats['timing_error']=str(ex)
        view.flush('XNU')

def collect(folder,wait=90,notify=None):
    previous=None
    stats=dict(boot_id=folder.name,started=now(),bytes=0,banner=False,device_seen=False)
    def update(state):
        nonlocal previous
        stats.update(state=state,updated=now())
        dest=folder/'xnu-usb.json'
        tmp=dest.with_suffix('.tmp')
        tmp.write_text(json.dumps(stats,indent=2)+'\n')
        tmp.replace(dest)
        # Keep the latest small boot trace available even during a long silence.
        # Avoid continually indexing multi-megabyte console floods.
        # If the header lands alone after a large boot log, publish the
        # rest of the panic too, even if the device then stops sending.
        marker=stats.get('panic_offset')
        cap=max(512*1024,(marker or 0)+521)
        change=(state,marker,min(stats['bytes'],cap))
        if notify and change!=previous:
            notify(dict(stats))
        previous=change
    update('waiting')
    bootlog.append(folder,'XNU','传卷结束，等待 PLR110XNU 串口')
    result='no-device'
    deadline=time.monotonic()+wait
    try:
        while time.monotonic()<deadline:
            seen,paths=serial_port()
            if seen and not stats['device_seen']:
                stats['device_seen']=True
                result='no-callout'
                update('enumerated')
            if len(paths)>1:
                result='ambiguous-callout'
                break
            if not paths:
                time.sleep(0.45)
                continue
            path=paths.pop()
            try:
                fd=os.open(path,os.O_RDWR|os.O_NOCTTY|os.O_NONBLOCK|os.O_NOFOLLOW)
            except FileNotFoundError:
                continue
            try:
                prepare(fd)
                stats.update(port=path,attached=now())
                update('attached')
                bootlog.append(folder,'XNU','串口已打开，等待首个字节')
                result=receive(fd,folder,stats,update)
            finally:
                os.close(fd)
            break
    except Exception as ex:
        stats['error']=type(ex).__name__+' '+str(ex)[:160]
        result='collector-error'
    update(result)
    bootlog.append(folder,'XNU',f"{result}  {stats['bytes']} B  banner={stats['banner']}")
    return stats
