"""Transport records for one matched PLR110 round, including device replies.
Only connection metadata and PLR protocol frames are retained. The large
outbound volume buffers already have a fixed SHA-256 manifest.
"""
import json,struct,time
from pathlib import Path

KINDS=('invalid','poll','notice','ep0_result','event_ack','setup','dcfg',
       'ep_command','queue_enter','rx','wc','error','poll_count','run',
       'setup_buffer','queue_return','running')

def decode(kind,value):
    row={'kind':KINDS[kind],'value':f'{value:016x}'}
    if kind==1:
        row.update(poll=value>>32,event_type=value>>24&255,status_low24=value&0xffffff)
    if kind==3:
        row.update(reads=value>>32,active=bool(value&1024),status=value>>12&15)
    if kind==4:
        w=value&0xffffffff
        row.update(ack_bytes=(value>>32)&0xfffc,event_word=f'{w:08x}')
        if w&1:row.update(device_event=w>>8&15,event_class=w>>1&127)
        else:row.update(physical_ep=w>>1&31,endpoint_event=w>>6&15)
    if kind==5:
        bm,request,v,index,length=struct.unpack('<BBHHH',value.to_bytes(8,'little'))
        row.update(bmRequestType=bm,bRequest=request,wValue=v,wIndex=index,wLength=length)
    if kind==6:row.update(address=value>>3&127)
    if kind==7:row.update(reg=f'{value>>32&0xffff:04x}',cmd=value&15)
    if kind==10:row.update(page_count=value>>48,base=hex(value&0xffffffffffff))
    return row

class Journal:
    def __init__(self,folder,nonce):
        self.nonce=int(nonce,16)
        self.folder=Path(folder)
        self.io=self.writes=self.sent=self.acks=self.received=self.requests=0
        self.start=time.monotonic_ns()
        self.log=None
    def __enter__(self):
        self.log=(self.folder/'usb-transfer.jsonl').open('x',buffering=1)
        self.record('wait_receiver',nonce=f'{self.nonce:016x}')
        return self
    def __exit__(self,typ,value,tb):
        self.record('closed',error=typ.__name__ if typ else None,requests=self.requests,
                    writes=self.writes,sent=self.sent,device_blocks=self.acks,
                    device_bytes=self.received,device_events=self.io)
        self.log.close()
    def record(self,event,**fields):
        row=dict(host_ns=time.time_ns(),elapsed_ns=time.monotonic_ns()-self.start,event=event,**fields)
        print(json.dumps(row,separators=(',',':')),file=self.log)
    def device(self,frame):
        magic=frame[:8]
        _,nonce,n,t,kind,v,u,w=struct.unpack('<8Q',frame)
        if nonce!=self.nonce:raise ValueError('USB trace nonce')
        if magic==b'PLR18IO2':
            if n!=self.io or n>=2048 or not 1<=kind<len(KINDS) or u or w:
                raise ValueError('invalid USB event')
            self.record('device_event',index=n,tick=t,**decode(kind,v))
            self.io+=1
        elif magic==b'PLR18CNT':
            if n>t or t-n>131072 or kind>256 or v>2048:raise ValueError('invalid USB counts')
            self.record('trace_extent',serial_start=n,serial_end=t,dxe=kind,usb=v,usb_lost=u,dxe_lost=w)
        elif magic==b'PLR18RXD':
            if (n!=self.acks+1 or n!=self.writes or t!=self.sent or not self.received<t
                or v<kind or u or w):raise ValueError('wrong RX receipt')
            self.acks=n;self.received=t
            self.record('device_rx',blocks=n,bytes=t,begin_tick=kind,end_tick=v)
        else:raise ValueError('unknown device trace')
    def write(self,handle,data):
        self.record('tx_start',ep=1,block=self.writes+1,size=len(data))
        done=handle.bulkWrite(0x01,data,timeout=4600)
        self.sent+=done
        self.writes+=1
        self.record('tx_return',ep=1,block=self.writes,size=done)
        return done
