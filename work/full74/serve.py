"""PLR110 firmware pull server. Only the private 22G100 media set is readable."""
from pathlib import Path
from contextlib import closing,contextmanager
import hashlib,os,sys,stat,ctypes,struct,json,time
import bootlog,portlog,usbjournal
D=Path(__file__).resolve().parent
OUT=D.parent/'fw-d74/out'
BASE=D.parent/'mu-board/cable'
EXPECTED_PLAN='9276b7e2d0e4270c4e24400727a27646450c29f0438ef4e12063cc16be58beb0'
from selected import OUT as ROUND,NONCE,INFO
HEAD=struct.Struct('<8sIIQQ32s')
LIMIT=1<<20
TOTAL=8659980407
class Fault(ValueError):pass

def plan():
    raw=(OUT/'media.json').read_bytes()
    if hashlib.sha256(raw).hexdigest()!=EXPECTED_PLAN:raise Fault('unexpected D74AP media manifest')
    rows=json.loads(raw)
    if len(rows)!=38 or sum(r['n'] for r in rows)!=TOTAL:raise Fault('unexpected plan')
    for i,row in enumerate(rows):
        if row['slot']!=i or row['file']!=f'V{i:02d}.BIN' or not 0<row['n']<=256<<20 or len(bytes.fromhex(row['sha256']))!=32:
            raise Fault('invalid slot')
    if sum((r['n']+LIMIT-1)//LIMIT for r in rows)!=8262:raise Fault('wrong USB block count')
    specs=b''.join(struct.pack('<QQ32s',r['n'],(r['n']+16383)&~16383,bytes.fromhex(r['sha256'])) for r in rows)
    specs+=b''.join(struct.pack('<QQ32s',0,n<<20,bytes(32)) for n in (4,256))
    folder=D/'link/out'
    firmware=(folder/'DarwinBoot.fw.efi').read_bytes()
    if hashlib.sha256(firmware).hexdigest()!=INFO['darwinboot']:
        raise Fault('unverified DarwinBoot')
    if firmware.count(specs)!=1:raise Fault('D74AP embedded segment table differs')
    return rows

def serve(read,write,rows):
    start=time.monotonic()
    total=0
    blocks=0
    for i,row in enumerate(rows):
        n=row['n']
        sha=bytes.fromhex(row['sha256'])
        with os.fdopen(os.open(OUT/'media/PLR110'/row['file'],os.O_RDONLY|os.O_NOFOLLOW),'rb',buffering=0) as volume:
            info=os.fstat(volume.fileno())
            if not stat.S_ISREG(info.st_mode) or info.st_size!=n or stat.S_IMODE(info.st_mode)!=0o400:raise Fault('unexpected file')
            for off in range(0,n,LIMIT):
                size=min(LIMIT,n-off)
                req=read()
                if req!=HEAD.pack(b'PLR18USB',i,size,off,n,sha):raise Fault(f'plan mismatch slot {i} offset {off}')
                buf=volume.read(size)
                if len(buf)!=size or write(buf)!=size:raise Fault('short transfer')
                total+=size
                blocks+=1
                if blocks==1 or not blocks%32 or total==TOTAL:
                    elapsed=time.monotonic()-start
                    record=dict(bytes=total,blocks=blocks,slot=i,elapsed=round(elapsed,2),MB_s=round(total/1e6/max(.01,elapsed),2))
                    with (ROUND/'progress.jsonl').open('a') as progress_file:
                        print(json.dumps(record),file=progress_file)
                    bootlog.progress(ROUND,record,TOTAL)
                    if blocks==1:print('first request served',record,flush=True)
        if i in (0,1,37) or (i+1)%4==0:print(f'{i+1}/38 segments sent, {total:,} bytes',flush=True)
    if (total,blocks)!=(TOTAL,8262):raise Fault('partial transfer')
    if read()!=HEAD.pack(b'PLR18END',38,blocks,total,0,bytes(32)):raise Fault('missing receipt')
    return dict(bytes=total,blocks=blocks,segments=len(rows),receiver_digest_check=True)

def select(ctx):
    devices=[]
    for d in ctx.getDeviceList(skip_on_error=True):
        if (d.getVendorID(),d.getProductID())!=(0x1209,1):continue
        settings=list(d.iterSettings())
        if len(settings)!=1:continue
        x=settings[0]
        if (x.getNumber(),x.getAlternateSetting(),x.getClass(),x.getSubClass(),x.getProtocol())!=(0,0,255,85,24):continue
        if sorted((e.getAddress(),e.getAttributes()&3) for e in x.iterEndpoints())!=[(1,2),(129,2)]:continue
        if d.getProduct()=='PLR110 UniXNU':devices.append(d)
    if len(devices)>1:raise Fault('ambiguous PLR110 cable')
    return devices[0] if devices else None

sys.path.insert(0,str(BASE/'deps'))
import usb1
usb1.loadLibrary(ctypes.CDLL(str(BASE/'deps/libusb_package/libusb-1.0.dylib')))
def prepare():
    rows=plan()
    for r in rows:
        st=(OUT/'media/PLR110'/r['file']).lstat()
        if not stat.S_ISREG(st.st_mode) or st.st_size!=r['n'] or stat.S_IMODE(st.st_mode)!=0o400:
            raise Fault('volume unavailable')
    with usb1.USBContext() as ctx:
        if select(ctx):raise Fault('old session not closed')
    return rows

@contextmanager
def _before_context_exit(callback):
    try:
        yield
    finally:
        if callback is not None:
            callback(sys.exc_info()[0] is None)

def listen(rows,note,android,wait_s=600,draining=None):
    # Matching descriptors alone never enable the sender. Require the current
    # boot nonce and the in-order board, loader and memory reports first.
    expected=[1,0x11,2,3,4,0x41,5]
    last=[]
    trace_counts=[0,0]
    console=bootlog.Serial(ROUND)
    mapping=D/'uefi/mu/Build/macanPkg/DEBUG_CLANGPDB/FV/Guid.xref'
    names={x[0][:8].lower():x[1] for l in mapping.read_text().splitlines() if len(x:=l.split())>=2}
    if not (ROUND/'guids.json').exists():(ROUND/'guids.json').write_text(json.dumps(names,indent=1))
    port=None
    link=portlog.Port()
    with usb1.USBContext() as ctx, _before_context_exit(draining), usbjournal.Journal(ROUND,NONCE) as wire:
        until=time.monotonic()+wait_s
        next_check=time.monotonic()+10
        errors=set()
        while True:
            snapshot=[(hex(d.getVendorID()),hex(d.getProductID()),d.getDeviceSpeed()) for d in ctx.getDeviceList(skip_on_error=True)
                      if d.getBusNumber()==20 and d.getPortNumber()==1]
            if snapshot!=port:note('port_20_1',snapshot);port=snapshot
            try:device=select(ctx)
            except usb1.USBError as e:
                if str(e) not in errors:
                    note('enumeration_error',str(e));errors.add(str(e))
                device=None
            if device:break
            if time.monotonic() < until:
                link.observe(note)
            if time.monotonic()>until:raise Fault('no matching receiver')
            if time.monotonic()>next_check:
                if android():raise Fault('ColorOS returned before receiver')
                next_check=time.monotonic()+3
            time.sleep(0.12)
        found=dict(bus=device.getBusNumber(),port=device.getPortNumber(),speed=device.getDeviceSpeed())
        note('receiver',found)
        wire.record('receiver',**found)
        # The bundled python-libusb1 implements context management on the
        # interface claim, but USBDeviceHandle itself only has close().
        with closing(device.open()) as h:
            if h.getConfiguration()!=1:raise Fault('unexpected configuration')
            with h.claimInterface(0):
                wire.record('claimed',configuration=1,interface=0)
                def take():
                    failure=None
                    while True:
                        timeout=48000
                        if failure:
                            # DarwinBoot Fail sends E4 before PlrCloseMedia emits E5.
                            # Only drain a failing active producer, never send more data.
                            timeout=int((failure-time.monotonic())*1000)
                            if timeout<=0:raise Fault('firmware failure e4, no e5')
                        try:
                            frame=bytes(h.bulkRead(0x81,64,timeout=timeout))
                        except Exception as exc:
                            if failure:raise Fault('firmware failure e4, tail '+type(exc).__name__) from exc
                            raise
                        if len(frame)!=64:raise Fault('invalid frame length')
                        if frame[:8] in (b'PLR18IO2',b'PLR18CNT',b'PLR18RXD'):
                            if expected[:1]==[1]:raise Fault('debug before handshake')
                            wire.device(frame)
                            continue
                        if frame[:8] in (b'PLR18EVT',b'PLR18DBG'):
                            _,nonce,n,t,g,code,st,pc=struct.unpack('<8Q',frame)
                            if nonce!=int(NONCE,16) or expected[:1]==[1]:raise Fault('wrong debug session')
                            if frame[:8]==b'PLR18EVT':
                                if n!=trace_counts[0] or n>=256:raise Fault('bad trace sequence')
                                trace_counts[0]+=1
                                wire.record('dxe',index=n,tick=t,driver=g,code=code,status=st,pc=pc)
                                ev=dict(i=n,tick=t,driver=names.get(f'{g:08x}',hex(g)),event=hex(code),status=hex(st),pc=hex(pc))
                                with (ROUND/'dxe.jsonl').open('a') as f:print(json.dumps(ev),file=f)
                                bootlog.dxe(ROUND,ev)
                            else:
                                size=n>>32
                                if (n&0xffffffff)!=trace_counts[1] or not 1<=size<=40 or n&0xffffffff>=65536:raise Fault('bad serial sequence')
                                wire.record('serial',index=trace_counts[1],size=size)
                                trace_counts[1]+=1
                                with (ROUND/'firmware.log').open('ab') as f:f.write(frame[24:24+size])
                                console.record(frame[24:24+size])
                            continue
                        if frame[:8]!=b'PLR18LOG':
                            if failure:raise Fault('firmware failure e4, unexpected tail')
                            if expected:raise Fault('missing firmware logs')
                            if frame[:8]==b'PLR18USB':
                                _,slot,size,off,length,digest=HEAD.unpack(frame)
                                last[:]=[slot,off]
                                wire.requests+=1
                                wire.record('request',ep=129,slot=slot,size=size,offset=off,
                                            total=length,sha256=digest.hex())
                            if frame[:8]==b'PLR18END':wire.record('end_receipt',raw=frame.hex())
                            return frame
                        _,nonce,stage,status,*args=struct.unpack('<8Q',frame)
                        if nonce!=int(NONCE,16):raise Fault('nonce mismatch')
                        wire.record('stage',id=stage,status=status,args=args)
                        if stage==0x11:note('debug_packets',list(trace_counts))
                        note('stage',dict(id=hex(stage),status=hex(status),values=list(map(hex,args)),raw=frame.hex()))
                        if failure:
                            raise Fault('firmware failure e4, e5 received' if stage==0xe5 else 'firmware failure e4, unexpected stage')
                        if stage==0xe4 and not expected and last:
                            failure=time.monotonic()+0.5
                            continue
                        if stage>=0xe0:raise Fault(f'firmware failure {stage:x}')
                        if not expected or stage!=expected.pop(0):raise Fault('unexpected stage')
                        if stage==2 and status:
                            # PlrBds sends its failure trace and terminal E1
                            # after this report. Keep the IN pipe open for it,
                            # while rejecting any request to start the loader.
                            expected[:]=[0xe1]
                        if stage==0x41 and not (args[0]>=0x8c0000000 and args[1]==1<<32 and args[0]+args[1]<=0xa00000000):
                            raise Fault('unexpected XNU range')
                        if stage==5 and args[:2]!=[(1<<40)-1]*2:raise Fault('incomplete volumes')
                try:
                    result=serve(take,lambda b:wire.write(h,b),rows)
                    note('volume_receiver',result)
                except Exception as exc:
                    wire.record('fault',type=type(exc).__name__,reason=str(exc)[:240],last_request=last or None,
                                sent=wire.sent,device_bytes=wire.received,device_blocks=wire.acks)
                    note('last_request',last or None)
                    raise
                finally:
                    console.flush()
                    note('trace_received',dict(events=trace_counts[0],serial_frames=trace_counts[1]))
