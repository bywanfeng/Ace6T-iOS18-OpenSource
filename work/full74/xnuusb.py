"""macOS receive-only XNU CDC adapter for the existing PLR18USB boot worker.
Derived from QcomXnuUsbDebug/scripts/collect-xnu-usb.py at de6d7548 (MIT).
This module has no dependency on ADB and sends no data or control commands.
"""
import datetime, errno, fcntl, json, os, plistlib, re, select, struct, subprocess, termios, time, tty
from collections import deque
import hashlib
import bootlog, bootresult, plrlogprivacy, plrui
import shutil, tempfile

# A 40-minute cutoff lost hours of the R59 overnight run. Keep the existing
# disconnect behavior. The expanded local trace gets a separate ceiling.
# Never reopen or restart a device.
DEFAULT_CAPTURE_SECONDS=12*60*60
CAPTURE_LIMIT=64*1024*1024
LOCAL_UI_LIMIT=32*1024**3
LOCAL_FREE_RESERVE=2*1024**3

def local_ui_profile(folder):
    # Select the local-only profile from the host's verified bundle manifest.
    # The device cannot enable verbatim messages via serial input.
    try:
        manifest=folder/'boot.json'
        if not re.fullmatch(r'[0-9a-f]{16}',folder.name) or manifest.is_symlink(): return False
        info=json.loads(manifest.read_bytes())
        args=info['payload']['kernel_args']
        return (info['nonce']==folder.name and info['machine']=='PLR110' and info['build']=='22G100' and
                info['donor']=='D74AP' and info['payload']['gpuaddon_checks']['local_ui'] is True and
                isinstance(args,list) and all(isinstance(x,str) for x in args) and
                [x for x in args if x.startswith('plr-ui-lag=')]==['plr-ui-lag=1'])
    except (ValueError, KeyError, TypeError, OSError):
        return False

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
        seconds=int(os.environ.get('PLR_XNU_SECONDS',DEFAULT_CAPTURE_SECONDS))
    limit=time.monotonic()+seconds
    local_ui=stats.get("boot_id")==folder.name and local_ui_profile(folder)
    cap=LOCAL_UI_LIMIT if local_ui else CAPTURE_LIMIT
    view=plrui.LocalView(folder,cap) if local_ui else bootlog.Serial(folder)
    panic=bootresult.PanicStream() if local_ui else None
    privacy=plrlogprivacy.Filter(local_ui=local_ui)
    digest=hashlib.sha256()
    stats.update(privacy='plr-local-ui-v1' if local_ui else 'plr-v1',sha256=digest.hexdigest(),redacted_lines=0,
                 time_limit_s=seconds,byte_limit=cap)
    timing=None
    intervals=deque()
    received=0
    previous_ns=None
    tail=b''
    next_report=time.monotonic()+3
    reported=0
    # A single decoded frame can exceed its input size. Project disk usage
    # across all three data files, in addition to the raw profile limit.
    live_base=0
    if local_ui:
        try: live_base=(folder/'live.log').lstat().st_size
        except OSError: pass
    budget=deque([(time.monotonic_ns(),live_base)])
    stop_free=None

    def snapshot():
        if local_ui:
            seconds_left=max(0,limit-time.monotonic())
            try:
                view.report(stats,seconds_left)
            except Exception as ex:
                stats['ui_health']=dict(warnings=['health_snapshot_failure'],
                    report_error=type(ex).__name__,deadline_remaining_s=int(seconds_left),estimated_capacity_s=None)
            try:
                free=shutil.disk_usage(folder).free
                stats['filesystem_free_bytes']=free if stop_free is None else stop_free
                h=stats['ui_health']
                if stats['filesystem_free_bytes']<=LOCAL_FREE_RESERVE:
                    h['warnings'].append('low_disk_space')
                files=stats['bytes']
                for name in ('xnu-rx.jsonl','live.log'):
                    try:files+=(folder/name).lstat().st_size
                    except FileNotFoundError:pass
                current=time.monotonic_ns()
                # Bounded rolling estimate; callbacks and panic notices can
                # also trigger this path between the usual three-second ticks.
                if current-budget[-1][0]>=10**9: budget.append((current,files))
                while len(budget)>1 and current-budget[1][0]>=60*10**9:budget.popleft()
                window=max(0,min(60,(current-budget[0][0])/1e9))
                rate=max(0,(files-budget[0][1])/window) if window else 0
                headroom=max(0,stats['filesystem_free_bytes']-LOCAL_FREE_RESERVE)
                left=int(headroom/rate) if rate else None
                h.update(disk_files_bytes=files,disk_headroom_bytes=headroom,
                         disk_rate_bytes_s=round(rate,1),estimated_disk_s=left)
                if headroom<=256*1024**2: h['warnings'].append('disk_reserve_near')
                deadline=h['deadline_remaining_s']
                if h['estimated_capacity_s'] is not None:
                    deadline=min(deadline,h['estimated_capacity_s'])
                if window>=10 and left is not None and left<deadline:
                    h['warnings'].append('disk_before_capture_limit')
            except OSError:
                stats['disk_status_unknown']=True
                stats['ui_health']['warnings'].append('disk_status_unknown')
            if stats.get('progress_failures'):
                stats['ui_health']['warnings'].append('progress_write_failure')
            if stats.get('timing_error'):
                stats['ui_health']['warnings'].append('rx_index_incomplete')

    def progress():
        snapshot()
        try:
            update('receiving')
        except (OSError,RuntimeError,ValueError,TypeError) as ex:
            if not local_ui: raise
            # A failed provisional status publication must not end capture.
            stats['progress_error']=type(ex).__name__
            stats['progress_failures']=stats.get('progress_failures',0)+1

    def publish(data):
        # This is the sole CDC write path. Every derivative sees only these
        # bytes, including live.log, boot-result, offsets, SHA-256 and callbacks.
        nonlocal tail, next_report, reported
        if not data:return
        pos=0
        while pos<len(data):
            n=sink.write(data[pos:])
            if not n:raise IOError('short XNU log write')
            digest.update(data[pos:pos+n])
            pos+=n
            stats.update(bytes=stats['bytes']+n,sha256=digest.hexdigest(),
                         redacted_lines=privacy.masked)
        while intervals and sum(intervals[0][:2])<=stats['bytes']:
            offset,length,stamp,received_ns=intervals.popleft()
            if timing is not None and 'timing_error' not in stats:
                try:
                    timing.write(json.dumps(dict(offset=offset,size=length,received=stamp,
                                               monotonic_ns=received_ns),separators=(',',':'))+'\n')
                except OSError as ex:stats['timing_error']=type(ex).__name__
        span=tail+data
        report=not reported or time.monotonic()>=next_report
        # A broken secondary viewer must never interrupt the raw byte sink.
        try:
            if local_ui:
                # Local profile passes each read through verbatim. Retain its
                # receipt, not the later time when decoding catches up.
                view.record(data,'XNU',previous_ns,stats.get('last_byte'))
            else:
                view.record(data,'XNU')
        except Exception as ex:
            if not local_ui: raise
            view.failed=type(ex).__name__
        if not stats['banner'] and (view.banner if local_ui else b'PLR XNU USB CDC ACM v1' in span):
            stats['banner']=True
            report=True
        positions=panic.feed(data) if local_ui else bootresult.panic_positions(span,len(tail))
        for source,start in positions:
            key=source+'_panic_offset'
            if key not in stats:
                offset=start if local_ui else stats['bytes']-len(span)+start
                stats[key]=offset
                if source=='first' or 'panic_offset' not in stats:
                    stats['panic_offset']=offset
                report=True
        tail=span[-48:]
        if report:
            next_report=time.monotonic()+3
            progress()
            reported=stats['bytes']

    raw=os.open(folder/'xnu.log',os.O_EXCL|os.O_CREAT|os.O_WRONLY|os.O_NOFOLLOW,0o600)
    try:
        with os.fdopen(raw,'wb',buffering=0) as sink:
            try:
                timing=(folder/'xnu-rx.jsonl').open('x',buffering=1)
                if local_ui: os.fchmod(timing.fileno(),0o600)
            except OSError as ex:stats['timing_error']=type(ex).__name__
            result='time-limit'
            while time.monotonic()<limit:
                if local_ui and stats.get('filesystem_free_bytes',LOCAL_FREE_RESERVE+1)<=LOCAL_FREE_RESERVE:
                    stop_free=stats['filesystem_free_bytes']
                    result='disk-limit'
                    break
                if not select.select([fd],[],[],0.5)[0]:
                    if (local_ui or stats['bytes']) and time.monotonic()>=next_report:
                        if local_ui or stats['bytes']!=reported:
                            progress()
                            reported=stats['bytes']
                        next_report=time.monotonic()+3
                    continue
                try:
                    data=os.read(fd,min(65536,cap-received))
                except BlockingIOError:continue
                except OSError as ex:
                    if ex.errno not in (errno.EIO,errno.ENXIO,errno.ENODEV):
                        publish(privacy.finish())
                        raise
                    stats['end_reason']=errno.errorcode[ex.errno]
                    result='disconnected'
                    break
                if not data:
                    stats['end_reason']='EOF'
                    result='disconnected'
                    break
                # Keep the original per-read timing, but publish an index entry
                # only after its corresponding captured bytes are on disk.
                received_ns=time.monotonic_ns()
                stamp=now()
                intervals.append((received,len(data),stamp,received_ns))
                if previous_ns is not None:
                    gap=received_ns-previous_ns
                    if gap>stats.get('max_gap_ns',0):
                        stats.update(max_gap_ns=gap,after_gap_offset=received)
                previous_ns=received_ns
                stats['last_byte']=stamp
                stats.setdefault('first_byte',stamp)
                received+=len(data)
                publish(privacy.push(data))
                if received>=cap:
                    result='size-limit'
                    break
            publish(privacy.finish())
            if stats['bytes']!=received or intervals:
                raise IOError('inconsistent XNU byte ranges')
            return result
    finally:
        if timing is not None:
            try:timing.close()
            except OSError as ex:stats['timing_error']=type(ex).__name__
        view.flush('XNU')
        if local_ui:
            panic.finish()
            snapshot()

def collect(folder,wait=90,notify=None):
    previous=None
    local=local_ui_profile(folder)
    if local:
        # Reserve the receipt before any callbacks or secondary writes, even
        # if an older reader stopped after publishing only its first record.
        for name in ('xnu.log','xnu-rx.jsonl','xnu-usb.tmp'):
            try:(folder/name).lstat()
            except FileNotFoundError:continue
            raise FileExistsError('prior capture artifacts present')
        flags=os.O_WRONLY|os.O_CREAT|os.O_EXCL|os.O_NOFOLLOW
        os.close(os.open(folder/'xnu-usb.json',flags,0o600))
    stats=dict(boot_id=folder.name,started=now(),bytes=0,banner=False,device_seen=False)
    def update(state):
        nonlocal previous
        stats.update(state=state,updated=now())
        dest=folder/'xnu-usb.json'
        if local:
            # Early serial states are available in the JSON receipt. The
            # optional boot-result callback performs synchronous indexing
            # and may wait on its output stream. Keep it out of active reads.
            temp=None
            try:
                with tempfile.NamedTemporaryFile('w',dir=folder,prefix='.status-',delete=False) as draft:
                    temp=draft.name
                    draft.write(json.dumps(stats,indent=2)+'\n')
                os.replace(temp,dest)
                temp=None
            finally:
                if temp is not None:
                    try:os.unlink(temp)
                    except OSError:pass
            if state in ('waiting','enumerated','attached','receiving'):return
        else:
            tmp=dest.with_suffix('.tmp')
            tmp.write_text(json.dumps(stats,indent=2)+'\n')
            tmp.replace(dest)
        # The legacy stream still sends its original bounded notifications.
        # The local stream sends a single terminal notification after EOF.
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
        stats['error']=type(ex).__name__  # exception text can contain unfiltered input
        result='collector-error'
    update(result)
    bootlog.append(folder,'XNU',f"{result}  {stats['bytes']} B  banner={stats['banner']}")
    return stats
