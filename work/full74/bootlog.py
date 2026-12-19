#!/usr/bin/env python3
"""Read-only PLR110 debug console. The existing libusb owner feeds this file.
Never claims a USB handle, starts a boot, or opens a network listener.
"""
from pathlib import Path
import re, datetime, os, sys, time, json
D=Path(__file__).resolve().parent
ROOT=D/'out'
STAGES={1:'USB 会话就绪',0x11:'显示交接',2:'RAM 文件系统连接',3:'DarwinBoot 入口',
        4:'加载器视频参数',0x41:'XNU 内存窗口',5:'三卷分配',0xe1:'BDS 返回',0xe4:'DarwinBoot 拒绝交接',0xe5:'卷接收中断'}
DXE={1:'进入',2:'返回',3:'加载',0x10:'启动 USB 控制器',0x11:'USB 初始化事件返回',
     0x12:'固件日志就绪',0x21:'查找 USB 协议',0x22:'启动 USB 设备',0x23:'等待枚举',
     0x24:'枚举完成',0x25:'枚举超时',0x26:'首次 USB 轮询已返回',0x27:'枚举事件错误',
     0x28:'传输事件错误',0x31:'接口版本不符',0x32:'单核服务已登记',0x33:'固件请求复位',
     0x3b:'USB 2.0 高速模式设置',0x3c:'USB 2.0 PHY 复位前状态',0x3d:'Mailbox 查找 SCM',
     0x3a:'Mailbox 未就绪，跳过失效的 SCMI 调用',0x38:'原厂板级设备树登记',0x39:'板级设备树初始化失败',0xee:'CPU 异常',0xe1:'固件退出',
     0x3e:'USB0 IOMMU 域状态',0x3f:'EP0 启动状态',0x40:'首笔 SETUP 描述符',
     0x41:'首次轮询耗时',0x42:'DWC3 事件与地址',0x43:'枚举通知',0x44:'EP0 命令回读',
     0x45:'接管前 USB0 映射',0x46:'HAL 登记后 USB0 映射',0x47:'启动前 USB0 映射',
     0x48:'只读 RAM 盘已有的文件系统'}
def clean(s):
    return ''.join(c if c.isprintable() else ' ' for c in str(s)).strip()
def append(folder,kind,detail):
    s=clean(detail)
    if not s:return
    line=f'{datetime.datetime.now().astimezone():%H:%M:%S.%f}'[:-3]+f'  {kind:5}  {s[:1100]}\n'
    try:
        fd=os.open(folder/'live.log',os.O_CREAT|os.O_WRONLY|os.O_APPEND|os.O_NOFOLLOW,0o600)
        try:os.write(fd,line.encode('utf8'))
        finally:os.close(fd)
    except OSError:
        pass # Failure of this secondary view cannot delay the USB transfer.
def note(folder,key,v):
    if key=='stage':
        st=int(v['id'],16)
        append(folder,'BOOT',f"{STAGES.get(st,v['id'])}  status={v['status']}  {' '.join(v['values'])}")
    elif key in ('port_20_1','port_20_4'):
        names={(0x05c6,0x900e):'高通 900E，未连接传卷服务，等待手机返回',
               (0x1209,1):'UniXNU，等待本轮握手',(0x18d1,0xd00d):'fastboot',
               (0x22d9,0x2769):'ColorOS USB',(0x22d9,0x2772):'ColorOS USB'}
        for a,b,speed in v:
            label=names.get((int(a,16),int(b,16)),'')
            append(folder,'USB',f'{a}:{b}  {label}')
        if not v:append(folder,'USB','已断开，等待固件或 ColorOS 重新枚举')
    elif key=='temporary_boot':
        append(folder,'BOOT',f"临时镜像提交 rc={v['rc']}  {v['response']}")
    elif key=='volume_receiver' and v==dict(bytes=8659980407,blocks=8262,segments=38,receiver_digest_check=True):
        append(folder,'HOST','volume_receiver  '+json.dumps(v,separators=(',',':')))
        append(folder,'MEDIA','PLR18END  手机已确认全部 38 段及整卷校验，USB 传卷结束')
    else:
        append(folder,'HOST',key+'  '+json.dumps(v,ensure_ascii=False,separators=(',',':')))
def dxe(folder,ev):
    code=int(ev['event'],16)
    extra=f"  PHY={ev['pc']}" if code==0x3c else ''
    if code==0x3e:extra=f"  domain={int(ev['pc'],16)>>8}  attached={int(ev['pc'],16)&255}"
    if code==0x3f:extra=f"  DCTL={int(ev['pc'],16)>>32:08X}  DSTS={int(ev['pc'],16)&0xffffffff:08X}"
    if code==0x40:extra=f"  buffer={ev['pc']}  ctrl={int(ev['status'],16)>>32:08X}  size={int(ev['status'],16)&0xffffffff:08X}"
    if code==0x41:extra=f"  first={int(ev['status'],16)/19200:.3f}ms  polls={int(ev['pc'],16)}"
    if code==0x42:extra=f"  first={int(ev['pc'],16)>>32}B  ack={int(ev['status'],16)}B  address={(int(ev['pc'],16)>>3)&127}"
    if code==0x43:extra=f"  first={ev['status']}  last={ev['pc']}"
    if code==0x44:extra=f"  reads={int(ev['pc'],16)>>32}  C80C={int(ev['pc'],16)&0xffffffff:08X}"
    if 0x45<=code<=0x47:extra=f"  SMR={ev['pc']}  匹配项={(int(ev['pc'],16)>>48)&255}"
    if code==0x48:extra=f"  handle={ev['pc']}"
    status='' if 0x40<=code<=0x43 else f"  status={ev['status']}"
    if code!=3:append(folder,'DXE',f"{ev['driver']}  {DXE.get(code,ev['event'])}{status}  tick={ev['tick']}{extra}")
def progress(folder,e,total):
    append(folder,'MEDIA',f"{100*e['bytes']/total:6.2f}%  {e['bytes']:,} / {total:,} B   {e['MB_s']} MB/s   V{e['slot']:02}  #{e['blocks']}")
class Serial:
    def __init__(self,folder):
        self.folder=folder
        self.partial=b''
    def record(self,data,src='MU'):
        def output(b):append(self.folder,src,b.decode('utf-8','replace'))
        lines=(self.partial+data).replace(b'\r',b'\n').split(b'\n')
        self.partial=lines.pop()
        for line in lines:
            if line:output(line)
        if len(self.partial)>=1024:
            output(self.partial)
            self.partial=b''
    def flush(self,src='MU'):
        if self.partial:self.record(b'\n',src)
def current():
    try:
        v=(ROOT/'pending').read_text().strip()
        if re.fullmatch('[0-9a-f]{16}',v) and (ROOT/v/'boot.json').is_file():return v
    except OSError:pass
def watch(follow=True):
    last=None
    pos=0
    print('Ace 6T  ·  UniXNU   |   USB 调试日志   |   关闭此窗口不影响引导',flush=True)
    while True:
        v=current()
        if v:
            if last!=v:
                last=v
                pos=0
                print(f'\n── {v}    {ROOT/v}/live.log ──',flush=True)
            try:
                with (ROOT/v/'live.log').open('rb') as f:
                    f.seek(pos)
                    for raw in f:
                        if not raw.endswith(b'\n'):break
                        print(clean(raw.decode('utf-8','replace')),flush=True)
                        pos+=len(raw)
            except FileNotFoundError:pass
        if not follow:return
        time.sleep(.2)
if __name__=='__main__':
    try:watch('--once' not in sys.argv[1:])
    except KeyboardInterrupt:pass
