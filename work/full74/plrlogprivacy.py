# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Length-preserving, fail-closed filtering of one PLR XNU CDC byte stream.

The standard profile releases only complete filtered records. The matched
local diagnostic image uses a byte-exact CDC sink, including partial and
non-UTF8 records. Never publish or upload the local capture.
"""
import re
import unicodedata

MAX_LINE = 4096
_CELL = rb'(?:CommCenter(?:MobileHelper)?|MobilePhone|callservicesd|WirelessRadioManagerd)'
_FX = re.compile(rb'FXLOG +[0-9]{1,7}\.[0-9]{3} ([A-Za-z][A-Za-z0-9_.-]{0,46})\[[0-9]{1,6}\] ')
_CATEGORY = re.compile(rb'privacy=protected event=(?:observed|error|timeout|denied|unsupported|unavailable|fault|unknown)')
_RADIO = re.compile(rb'PLR radio v2 sample=[0-9] auth=[01] ready=[01] port_errno=([0-9]{1,3})')
_RADIO_BUILD = re.compile(rb'PLR radio worker_bytes=[1-9][0-9]{4,5} auto_start=0')
_MPSS = re.compile(rb'PLR MPSS v1 sample=([0-9]) result=([0-9]{1,2}) items=([0-9]{1,2}) state=([0-9]{1,3}) restart=([01])')
_LATE = rb' sample=([1-9][0-9]) elapsed_s=([0-9]{1,6}) changed=[01] '
_RADIO_LATE = re.compile(rb'PLR radio v3' + _LATE + rb'auth=([01]) ready=([01]) port_errno=([0-9]{1,3})')
_MPSS_LATE = re.compile(rb'PLR MPSS v2' + _LATE +
                        rb'result=([0-9]{1,2}) items=([0-9]{1,2}) state=([0-9]{1,3}) restart=([01])')
_SB_TRAP = re.compile(rb'PLR SB trap n=[1-9][0-9]{0,8} pid=[1-9][0-9]{0,5} pc=([0-9a-f]{1,12}) lr=([0-9a-f]{1,12}) '
                      rb'base=([0-9a-f]{1,12}) cacheSlide=[0-9a-f]{1,8} frames=([0-4]) err=[0-9]{1,3} trunc=[01] '
                      rb'bt=([0-9a-f]{1,12}),([0-9a-f]{1,12}),([0-9a-f]{1,12}),([0-9a-f]{1,12})')
_UI_WAIT = re.compile(rb'PLR uiwait v1 slot=([0-2]) kind=([12]) us=([0-9]{1,20}) wait_us=([0-9]{1,20}) '
                      rb'pc=([0-9a-f]{1,12}) lr=([0-9a-f]{1,12}) base=([0-9a-f]{1,12}) slide=([0-9a-f]{1,8}) '
                      rb'frames=([0-4]) err=([0-9]{1,3}) bt=([0-9a-f]{1,12}),([0-9a-f]{1,12}),'
                      rb'([0-9a-f]{1,12}),([0-9a-f]{1,12})')
_DATA = re.compile(rb'PLR data T([0-9]{1,6}) KiB=([0-9]{1,7})/1048576 rd=([0-9]{1,20}) wr=([0-9]{1,20}) '
                   rb'full=([0-9]{1,20}) alloc=([0-9]{1,20}) short=([0-9]{1,20})')


# Compact UI process labels. Source len(UI_NAMES)+1 carries its actual
# basename. These labels are not an inclusion list.
UI_NAMES = (
    'backboardd', 'SpringBoard', 'iconservicesagent', 'Preferences', 'cameracaptured',
    'lsd', 'runningboardd', 'PosterBoard', 'Camera', 'Measure',
    'configd', 'wifid', 'audiomxd', 'mediaserverd', 'locationd',
    'bluetoothd', 'CommCenter', 'VirtualAudio', 'ace6t-wifi-dhcp', 'coreaudiod',
    'MobilePhone', 'callservicesd', 'WirelessRadioManagerd', 'powerd', 'powerlogHelperd',
    'PerfPowerServicesExtended', 'PerfPowerServices', 'powerdatad', 'PowerUIAgent', 'batteryintelligenced',
    'voicememod', 'VoiceMemos', 'Compass', 'arkitd', 'arkitcore',
    'posterboardd', 'corebrightnessd', 'assetsd', 'ReportCrash', 'ace6t-touch-state',
    'audioclocksyncd', 'mediaplaybackd',
)
_FXUI = re.compile(rb'FXUI v1 us=([1-9][0-9]{0,19}) src=([1-9]|[1-3][0-9]|4[0-2]) pid=([1-9][0-9]{0,5}) '
                   rb'n=([0-9]{1,10}) k=([1-6]) i=([0-9]{1,3}) end=([01]) cut=([01]) '
                   rb'((?:[ -\x27\x29-\x5b\x5d-\x7e]|\\x[0-9a-f]{2}){0,128})')
_FXUI2 = re.compile(rb'FXUI v2 us=([0-9]{1,20}) src=([1-9]|[1-3][0-9]|4[0-3]) pid=(-?[0-9]{1,10}) '
                    rb'n=([1-9][0-9]{0,19}) type=([0-9a-f]{1,8}) mt=([0-9a-f]{1,16}) tid=([0-9a-f]{1,16}) lv=([0-9a-f]{1,2}) '
                    rb'i=([0-9]{1,20}) end=([012]) z=([0-9a-f]{2}) '
                    rb'((?:[ -\x27\x29-\x5b\x5d-\x7e]|\\x[0-9a-f]{2})*)')
_FXUI3 = re.compile(rb'FXUI v3 src=([1-9]|[1-3][0-9]|4[0-3]) pid=(-?[0-9]{1,10}) n=([1-9][0-9]{0,19}) '
                    rb'([0-9a-f]{1,16}) ([0-9a-f]{1,8}) ([0-9a-f]{1,16}) ([0-9a-f]{1,16}) ([0-9a-f]{1,2}) '
                    rb'([1-9][0-9]{0,19}) ([0-9a-f]{1,16}) ([0-9a-f]{8})')
_UI_ASSET = re.compile(rb'PLR asset /Applications/Preferences\.app/AppIcon60x60@2x\.png rc=([0-9]{1,3})')
_MAX32 = (1<<32)-1
_MAX64 = (1<<64)-1

def ui_frame(line):
    if line.startswith(b'FXUI v3 '):
        if not (m:=_FXUI3.fullmatch(line)): return None
        source,pid,n=map(int,m.groups()[:3])
        at,typ,ticks,tid,level=(int(v,16) for v in m.groups()[3:8])
        base,stamp,check=int(m[9]),int(m[10],16),int(m[11],16)
        if (not -(1<<31)<=pid<(1<<31) or n>_MAX64 or not 0<n-base<=256
                or not 0<=at-stamp<=250000): return None
        return (at,source,pid,n,typ,0,1,0,b'',ticks,tid,level,base,stamp,check)
    if line.startswith(b'FXUI v2 '):
        if len(line)>254 or not (m:=_FXUI2.fullmatch(line)): return None
        at,source,pid,n=map(int,m.groups()[:4])
        typ,ticks,tid,level=(int(v,16) for v in m.groups()[4:8])
        part,last=int(m[9]),int(m[10])
        if (at>_MAX64 or n>_MAX64 or part>_MAX64 or not -(1<<31)<=pid<(1<<31) or
                (not last and len(line)<251) or len(m[12])!=int(m[11],16)): return None
        return (at,source,pid,n,typ,part,last,0,m[12],ticks,tid,level)
    if len(line) > 254 or not (m := _FXUI.fullmatch(line)): return None
    at, source, pid, number, kind, index, last, clipped = map(int, m.groups()[:-1])
    if (at>_MAX64 or number>_MAX32 or index>131 or len(m[9])>128 or
            (not last and len(m[9])<125)): return None
    return (at, source, pid, number, kind, index, last, clipped, m[9])

# Use a strict field list for machine telemetry. Ordinary UI errors in FXUI
# have no keyword or number substitution applied to the message body.
def _schema(prefix, names, limits, extra=None):
    names = names.split()
    assert len(names)==len(limits)
    return (prefix.encode(), names, limits, extra)

PROBE_KINDS=('PLR icons v1','PLR graphic v1','PLR LCS v1','PLR LCS v2')
RADIO_SPANS=('smem','dsm1','dsm2_disabled','mpss','modem_dtb','ipa','ipa_gsi','gpu_ucode')
RADIO_PAGES=(512,20736,3712,55296,128,16,10,2)
def _radio_span(row):
    """Mirror PlrRadioComplete. Incomplete/overlapping maps are useful evidence."""
    if row['pages']!=RADIO_PAGES[row['id']] or row['cross']%256: return False
    covered=not row['cross']
    for suffix in ('','2'):
        seen,reserved,types,flags=(row[key+suffix] for key in ('seen','reserved','types','flags'))
        if not reserved<=seen<=row['pages']: return False
        covered &= reserved==row['pages'] and types==1 and not flags & ~14
    return row['covered']==covered

_UI_SCHEMAS = (
    _schema('PLR ramdisk v1','cause usedKiB capKiB poolKiB freePages trim reclaimed zero full alloc short',
            (6,1048576,1048576,1048576,262144)+(_MAX64,)*6,
            lambda r:r['cause'] and r['capKiB']==1048576 and not r['usedKiB']%4 and not r['poolKiB']%16
            and r['usedKiB']+4*r['freePages']<=r['poolKiB']),
    _schema('PLR ramslab v1','us poolKiB pinnedKiB idleKiB pendingKiB returnedKiB splitTrim splitZero',
            (_MAX64,)+(1048576,)*4+(_MAX64,)*3,
            lambda r:r['idleKiB']+r['pinnedKiB']<=r['poolKiB'] and not any(r[k]%16 for k in
                     ('poolKiB','pinnedKiB','idleKiB','pendingKiB','returnedKiB'))),
    _schema('PLR rampack v1','us took_us scan moved dropped busy',
            (_MAX64,_MAX64,524288,4096,4096,1),
            lambda r:r['moved']<=r['scan'] and (r['scan'] or r['dropped'] or r['busy'])),
    _schema('PLR ramwatch v1','n us ok usedKiB poolKiB rd wr full alloc short',
            (_MAX32,_MAX64,1,1048576,1048576)+(_MAX64,)*5,
            lambda r:r['n'] and not r['usedKiB']%4 and not r['poolKiB']%16 and r['usedKiB']<=r['poolKiB']
            and (r['ok'] or not any(v for k,v in r.items() if k not in ('n','us')))),
    _schema('PLR peers v1','sample ref adsp aitems wpss witems',(98,8,7,31,7,31),
            lambda r:not (r['adsp'] and r['aitems'] or r['wpss'] and r['witems'])),
    _schema('PLR osloss v1','us stream persistent msgbuf streamed',(_MAX64,)*5),
    _schema('PLR uimon v1','us callbacks last_us emitter_us beat_us blocked',(_MAX64,)*6,
            lambda r:max(r['last_us'],r['emitter_us'],r['beat_us'])<=r['us']),
    _schema('PLR touchmark v1','n hid attn_us read_us hid_us skipped unpaired',
            (_MAX32,_MAX32,_MAX64,_MAX64,_MAX64,_MAX32,_MAX32),
            lambda r:r['n'] and r['attn_us']<=r['read_us']<=r['hid_us'] and bool(r['hid'])==bool(r['hid_us'])),
    _schema('PLR touchio v1','first_us last_us reads accepted errors fast read_peak_us dispatch_peak_us',
            (_MAX64,_MAX64)+(_MAX32,)*4+(_MAX64,_MAX64), lambda r:r['first_us']<=r['last_us']),
    _schema('PLR joinrx v1','gen tier phase rc skip1 skip3 busy returns',
            (_MAX32,2,255,_MAX32,_MAX32,_MAX32,4,_MAX32),lambda r:r['busy'] in (0,2,4)),
    _schema('PLR wlanstop v1','on joining linked',(1,1,1)),
    _schema('PLR wlandaemon v1','present replaced',(1,1)),
    _schema('PLR wlanidle v1','status phase',(_MAX32,255)),
    _schema('PLR wlanrx v1','pipe fault',(2,16)),
    _schema('PLR wlanrx v1','pipe drop count',(2,16,_MAX32)),
    _schema('PLR aroute v1','file records packets max rc ms sent play',(_MAX32,)*5+(_MAX64,0,0)),
    _schema('PLR acredit v1','ms online tx40 gpr need sent',(_MAX64,3,_MAX32,_MAX32,_MAX32,0)),
    _schema('PLR usbq v1','pending peak capacity',(4194304,)*3,
            lambda r:r['capacity'] in (16384,1048576,4194304) and r['pending']<=r['peak']<=r['capacity']),
    _schema('PLR apm v1','step ms sent answers errors timeouts ignored mismatch lost broken tx40 dxewin late last',
            (5,_MAX64,3,3,3,3,_MAX32,_MAX32,1,1,48,1,3,_MAX32),
            lambda r:r['step']>0 and r['answers']+r['errors']+r['timeouts']<=r['sent']),
    _schema('PLR audio v1','phase apm rpc heap pool4m wait_ms polls rc assign audio_dma play',
            (2,0x7fffffff,7,7,1,_MAX32,601,0x7fffffff,0,0,0),
            lambda r:r['phase']>0 and (r['phase']==1)==(r['rpc']==7) and
            (not r['pool4m'] or r['heap']==7) and (r['apm']!=0)==(r['rpc']==6) and
            (not r['apm'] or r['apm']==r['rc']) and
            (r['rc']>0 or (r['apm']==r['rc'] and r['rc'] in (-4,-6) and not r['polls'] and not r['wait_ms']))),
    _schema('PLR rmap v1','valid raw final',(1,2048,2048),
            lambda r:r['valid'] or not (r['raw'] or r['final'])),
    _schema('PLR rspan v1','id pages seen reserved types flags seen2 reserved2 types2 flags2 cross covered',
            (7,65535)+(65535,65535,65535,255)*2+(1792,1),_radio_span),
    _schema('PLR LCS v1', 'sample item files path ext parent host member err',(2,2,15,63,5,5,5,4,255)),
    _schema('PLR LCS v2','sample item ms end bid url child urlchild uuid src have same reuse err',
            (2,2,_MAX64,_MAX64)+(21,)*5+(4,31,31,30,31),
            lambda r:r['end']>=r['ms'] and not r['reuse']%2),
    _schema('PLR graphic v1','sample kind scale placeholder w h alpha opaque span rc',
            (1,3,3,2,512,512,262144,256,255,7),
            lambda r:r['scale']>=2 and r['alpha']<=r['w']*r['h'] and
            (not r['span'] or r['opaque']>=2) and
            (not (r['alpha'] or r['opaque'] or r['span']) if r['rc'] else r['w']*r['h']>0)),
    _schema('PLR icons v1', 'sample kind cache w h alpha rc', (1,5,4,512,512,262144,7),
            lambda r: (not r['alpha'] if r['rc'] else 0 < r['w']*r['h'] and r['alpha']<=r['w']*r['h'])),
    _schema('PLR metal v1', 'role event', (5,6), lambda r: r['role']>0 and (r['event']!=0 or r['role']==3)),
    _schema('PLR wlan v1', 'kind code err n', (3,255,255,_MAX32), lambda r:r['n']>0),
    _schema('PLR wlan v3','sample short prefix stale busy',(64,)+(_MAX32,)*4,lambda r:r['sample']>0),
    _schema('PLR wlan v2', 'sample daemon opens req scans reads joins events errors',
            (64,1)+(_MAX32,)*7, lambda r:r['sample']>0),
    _schema('PLR gpuwait v1', 'role stage client hid us gate_us call_us fence rc why',
            (5,4,_MAX32,_MAX32)+(_MAX64,)*4+(_MAX32,3), lambda r:r['role']>0 and r['stage']>=3),
    _schema('PLR gpu v1', 'role stage ok fail timeout rc lost', (5,5)+(_MAX32,)*4+(1,)),
    _schema('PLR present v1', 'n result path gap_us prepare_us import_us build_us submit_us release_us check_us store_us finish_us total_us checked',
            (_MAX32,_MAX32,9,_MAX32)+(99999999,)*8+(_MAX32,1)),
    _schema('PLR gap v1', 'f hid kind phase input_us retire_us gap_us age_us',
            (_MAX32,_MAX32,3,3)+(_MAX64,)*4),
    _schema('PLR gapstat v1', 'sample kind total lt17 lt34 lt50 lt100 lt500 lt1000 lt5000 ge5000 peak_us',
            (_MAX32,2)+(_MAX32,)*9+(_MAX64,)),
    _schema('PLR swipe v1', 'n f hid phase hid_us valid_us start_us post_us retire_us mode',
            (_MAX32,)*3+(3,)+(_MAX64,)*5+(3,)),
    _schema('PLR uiwaitloss v1','slot lost',(2,_MAX32),lambda r:r['lost']>0),
    _schema('PLR uiedge v1','slot kind us wait_us pid tid peer phase',
            (2,2,_MAX64,_MAX64,_MAX32,_MAX64,_MAX32,3),
            lambda r:r['kind'] and r['phase'] and r['tid'] and r['wait_us']>=16000),
    _schema('PLR uiipc v1', 'ms touch slot pre span sync reply block err us peak hold lost',
            (_MAX64,_MAX64,2,1)+(_MAX32,)*9),
    _schema('PLR ramio v1', 'us op blocks gate_us work_us rc', (_MAX64,2,4194304,_MAX64,_MAX64,6)),
    _schema('PLR ramfirst v1', 'us n cause write block blocks usedKiB poolKiB freePages',
            (_MAX64,_MAX64,5,1,4194303,4194304,1048576,1048576,262144),
            lambda r: r['cause']>=3 and 0<r['blocks']<=4194304-r['block']
                      and r['usedKiB']+r['freePages']*4<=r['poolKiB']),
    _schema('PLR uilag v1', 'ms touch slot fg pre span n cpu cs run queue wait hint age rq gap',
            (_MAX64,_MAX64,5,1,1)+(_MAX32,)*7+(31,_MAX32,_MAX32,_MAX32)),
    _schema('PLR ifname v1', 'ms n state marks alias alt quiet complete timeout',
            (_MAX64,15,6,255,6,255,_MAX32,_MAX32,_MAX32)),
    _schema('PLR uiprio v1','us src sent drop busy',(_MAX64,len(UI_NAMES),_MAX32,_MAX32,_MAX32),
            lambda r:r['src']>0),
    _schema('PLR dhcpparent v1','stage rc',(5,_MAX32)),
    _schema('PLR uiclock v1','us before continuous after numer denom',(_MAX64,)*4+(_MAX32,)*2,
            lambda r: r['before']<=r['after'] and r['numer'] and r['denom']),
    _schema('PLR uievent v1','us event error',(_MAX64,_MAX32,_MAX32)),
    _schema('PLR uiflow v1','us entries no_path format_failed exceptions blocked peak_us bytes write_errors',
            (_MAX64,)*9),
    _schema('PLR uistat v2','us src input miss queued attempts sent format_us peak_us',
            (_MAX64,len(UI_NAMES)+1)+(_MAX64,)*7,lambda r:r['src']>0 and r['sent']<=r['attempts']),
    _schema('PLR uistream v1','us callbacks errors missing last_us',(_MAX64,)*5),
    _schema('PLR gputhread v1','us role status tid n',(_MAX64,3,4,_MAX64,_MAX32),
            lambda r: r['role']>0 and (r['status']!=0 or r['tid']>0)),
    _schema('PLR gpuack v1','us client role rc',(_MAX64,_MAX32,5,_MAX32)),
    _schema('PLR gputime v1','us stage duration_us n',(_MAX64,7,_MAX64,_MAX32)),
    _schema('PLR uistat v1', 'us src seen sent drop evict cut busy pending input miss format_us peak_us',
            (_MAX64,len(UI_NAMES))+(_MAX32,)*6+(4,_MAX32,_MAX32,_MAX64,_MAX64),
            lambda r:r['src']>0),
)
_UI_PREFIXES = tuple(p.rsplit(b' ',1)[0]+b' ' for p,*_ in _UI_SCHEMAS)+(b'PLR uiwait ',b'PLR uistall ')
_UI_PREFIXES += (b'PLR pace ',b'PLR touchstat ')
_SMALL=rb'(0|[1-9][0-9]{0,9})'
_WIDE=rb'(0|[1-9][0-9]{0,19})'
_HEAD=rb' n='+_SMALL+rb' kind='+_SMALL+rb' total='+_SMALL
_PACE=re.compile(rb'PLR pace v1'+_HEAD+rb' sum_us='+_WIDE+rb' peak_us='+_WIDE+rb' bins='+b','.join([_SMALL]*8))
_TOUCHSTAT=re.compile(rb'PLR touchstat v1'+_HEAD+rb' bins='+b','.join([_SMALL]*7)+rb' peak_us='+_WIDE)
def _histogram(line,frame):
    match=(_PACE if frame else _TOUCHSTAT).fullmatch(line)
    if not match: return None
    n,kind,count,*tail=map(int,match.groups())
    if not 0<n<=_MAX32 or kind>(5 if frame else 4) or count>_MAX32: return None
    if frame:
        duration,peak,*bins=tail
        if not count or not peak<=duration<=min(_MAX64,count*peak): return None
        limits=(8334,11112,16667,20001,33334,50001,100001) if kind<=1 else (500,1000,1500,2000,3000,4000,8000)
    else:
        *bins,peak=tail
        limits=(1000,2000,4000,8000,16000,34000)
    if sum(bins)!=count or peak>_MAX64 or (not count and peak): return None
    if count and sum(peak>=x for x in limits)!=max(i for i,b in enumerate(bins) if b): return None
    row=dict(n=n,kind=kind,total=count,bins=bins,peak_us=peak)
    if frame:
        if not sum(b*l for b,l in zip(bins,(0,*limits)))<=duration<=sum(b*min(peak,l-1) for b,l in zip(bins,(*limits,peak+1))): return None
        row['sum_us']=duration
    return ('PLR pace v1' if frame else 'PLR touchstat v1'),row

def ui_metric(line):
    if len(line)>254: return None
    if line.startswith((b'PLR pace ',b'PLR touchstat ')): return _histogram(line,line.startswith(b'PLR pace '))
    if line.startswith(b'PLR data T'):
        m=_DATA.fullmatch(line)
        if not m: return None
        r=dict(zip(('t','usedKiB','rd','wr','full','alloc','short'),map(int,m.groups())))
        if r['usedKiB']>1048576 or r['usedKiB']%4 or max(r.values())>_MAX64: return None
        return 'PLR data',dict(r,capKiB=1048576)
    pending=line.startswith(b'PLR uistall v1 ')
    if m:=_UI_WAIT.fullmatch((b'PLR uiwait v1 '+line[15:]) if pending else line):
        slot,kind,start,elapsed=map(int,m.groups()[:4])
        pc,lr,base,slide=(int(v,16) for v in m.groups()[4:8])
        count,err=map(int,m.groups()[8:10])
        bt=[int(v,16) for v in m.groups()[10:]]
        if (start>_MAX64 or not 16000<=elapsed<=_MAX64 or err>255 or any(bt[count:]) or
                any(not v for v in bt[:count]) or
                any(v and (v<4096 or v & 3) for v in [pc,lr,base,*bt])): return None
        return ('PLR uistall v1' if pending else 'PLR uiwait v1'),dict(slot=slot,kind=kind,us=start,wait_us=elapsed,pc=pc,lr=lr,
                                    base=base,slide=slide,frames=count,err=err,bt=bt[:count])
    for prefix,names,limits,extra in _UI_SCHEMAS:
        if not line.startswith(prefix+b' '): continue
        parts=line[len(prefix)+1:].split(b' ')
        if len(parts)!=len(names): continue
        values={}
        for word,key,maximum in zip(parts,names,limits):
            label,_,value=word.partition(b'=')
            if label!=key.encode() or not 1<=len(value)<=20: return None
            if prefix==b'PLR audio v1' and key in ('apm','rc') and value in (b'-4',b'-6'):
                number=int(value)
            elif key=='rc' and prefix in (b'PLR gpu v1',b'PLR gpuwait v1',b'PLR gpuack v1'):
                if not re.fullmatch(rb'(?:0|[1-9a-f][0-9a-f]{0,7})',value): return None
                number=int(value,16)
            else:
                if not value.isdigit() or value.startswith(b'0') and len(value)>1: return None
                number=int(value)
            if number>maximum: return None
            values[key]=number
        if extra and not extra(values): return None
        return prefix.decode(),values
    return None


def _checked_diagnostic(line):
    if m := _RADIO_LATE.fullmatch(line):
        seq, age, auth, ready, err = map(int, m.groups())
        return seq <= 98 and age <= 604800 and ready <= auth and err <= 255 and (ready or err)
    if m := _MPSS_LATE.fullmatch(line):
        seq, age, outcome, items, bits, restart = map(int, m.groups())
        return (seq <= 98 and age <= 604800 and outcome <= 10 and items <= 31 and not bits & ~0x8f
                and (not (bits or restart) if outcome else bool(items & 2)))
    if m := _SB_TRAP.fullmatch(line):
        pc, lr, base, frames, *bt = [int(v, 16) for v in m.groups()]
        return (not any(bt[frames:]) and
                all(not v or (4096 <= v < (1 << 48) and not v & 3) for v in [pc,lr,base,*bt]))
    if line.startswith((b'PLR ramdisk ',b'PLR data T')):
        return ui_metric(line) is not None
    return False

# Actual watchdogd records have a monotonic tick prefix. Keep only typed,
# anchored records. Error suffixes can carry free-form text and stay masked.
_WD = rb'watchdogd: service-monitoring thread: [0-9]{1,20}: '
_WD_SERVICE = rb'(?:' + _CELL + rb'|audiomxd|mediaserverd|backboardd|SpringBoard|wifid|thermalmonitord|logd|configd|powerd)'
_WD_OK = re.compile(_WD + rb'INFO: watchdog poll for service ' + _WD_SERVICE +
                    rb' returned successfully, [0-9]{1,9} successful checkins')
_WD_ERR = re.compile(_WD + rb'ERROR: checkin with service: ' + _WD_SERVICE + rb'(?=$| )')
_WD_WIFI = re.compile(_WD + rb'ERROR: bootstrap_look_up service: com\.apple\.wifid\.watchdog failed with error: Unknown service name')
# PlrWifiConfig writes Unix seconds, unlike logdump's shorter relative time.
# Strip the epoch rather than expanding generic FXLOG or digit allowances.
_WIFI_HELPER = re.compile(rb'FXLOG (?:[0-9]{10}|\[redacted\])\.000 (ace6t-wifi-dhcp\[[1-9][0-9]{0,5}\] '
                          rb'station=(?:none|en(?:[0-9]|[12][0-9]|3[01])) config=[0-9]{1,3} '
                          rb'link=(?:-1|[01]) ipv4=(?:-1|[01]) lease=(?:-1|[01]))')
# The three GLINK byte counts can look like a telephone number to _DIGITS.
_WIFI_SURVEY = re.compile(rb'Ace6t Wi-Fi survey: SMEM=[0-9]{1,3} state=[0-9a-f]{1,8} '
                          rb'GLINK=[0-9]{1,5}/[0-9]{1,6}/[0-9]{1,6} WLAN=[0-9a-f]{1,8} direct=[0-9a-f]{1,8}')
_BB = re.compile(rb'PLR BB fault n=[0-9]{1,10} pid=[0-9]{1,6} pc=[0-9a-f]{1,16} cacheSlide=[0-9a-f]{1,8} '
                 rb'esr=[0-9a-f]{1,8} code=[0-9a-f]{1,16} map=(?:-1|[012]) prot=[0-7] attr=[0-9a-f]{1,3} '
                 rb'off=[0-9a-f]{1,16} size=[0-9a-f]{1,16} span=[0-9a-f]{1,16} room=[0-9a-f]{1,16} pair=[01] mod16=(?:[0-9]|1[0-5])')
_BOUNDS = re.compile(rb'PLR surface bounds ok=[01] n=[0-9]{1,10} w=[0-9]{1,20} h=[0-9]{1,20} '
                     rb'stride=[0-9]{1,20} alloc=[0-9]{1,20} length=[0-9]{1,20} format=[0-9a-f]{1,8} planes=[0-9]{1,10}')
_STATUS = re.compile(
    rb'(?:PLR exec [0-9]{1,6} ' + _CELL +
    rb'|PLR exit request [0-9]{1,6} ' + _CELL + rb' wait-status=[0-9a-f]{1,4}'
    rb'|watchdog poll for service ' + _CELL + rb' returned successfully'
    rb'|ERROR: checkin with service: ' + _CELL + rb')(?=$|[ .,(])')
# A previous sensitive or oversized record may have embedded line breaks.
# Resume only at recognisable independent diagnostic records.
_START = re.compile(rb'(?:PLR |PLR110 |FXLOG |ACE6T[_ ]|Ace6t |GPU |QCOM |watchdog |ERROR: checkin |'
                    rb'panic\(cpu |Darwin Kernel Version |Apple80211 |Wi-Fi |ace6t-wifi-dhcp\[)')
_PANIC = re.compile(rb'(?:PLR FIRST panic\(cpu|panic\(cpu [0-9]{1,3} caller )')
_PRIVATE = re.compile(
    r'commcenter|mobilephone|callservicesd|wirelessradiomanagerd|baseband|telephony|cellular|'
    r'iccid|imsi|imei|msisdn|subscriber|serialnumber|deviceid|udid|ecid|equipmentid|'
    r'phone|dial|callerid|callid|callee|voicemail|contact|simstatus|simcard|simslot|esim|'
    r'uim|qmi|qrtr|mpss|suci|impu|impi|credential|password|passcode|authorization|authkit|token|account|keybag|'
    r'ssid|macaddress|activation|anisette|手机号|电话号码|卡号|拨号|来电|序列号|验证码'
)
_LABELED = re.compile(r'\b(?:s[._ -]*i[._ -]*m|(?:m[._ -]*)?e[._ -]*i[._ -]*d|sn|serial|sms|ims|sip|tel|pin|puk)\b|\*\s*#|@|'
                       r'\b(?:[0-9a-f]{2}[:-]){5}[0-9a-f]{2}\b|\b[0-9a-f]{20,}\b')
# Do not mistake boot-relative microseconds and hexadecimal program counters for a phone number.
_TELEMETRY = re.compile(r'\b(?:(?:us|prep_us|copy_us|total_us|ticks|time_us)=[0-9]{1,20}|'
                        r'(?:pc=|cacheslide=|base=|0x)[a-f0-9]{1,16})\b')
_DIGITS = re.compile(r'(?<![a-z0-9])(?:[0-9][ ()/.-]{0,3}){7,}[0-9](?![a-z0-9])|'
                     r'\+[0-9][ ()/.-]*[0-9]|[0-9]{10,}')


def _sensitive(value):
    try:
        text = unicodedata.normalize('NFKC', value.decode('utf-8')).casefold()
    except UnicodeError:
        return True
    if not text.isprintable() and not text.replace('\t', ' ').isprintable():
        return True
    compact = re.sub(r'[\W_0-9]+', '', text)
    return bool(_PRIVATE.search(compact) or _LABELED.search(text)
                or _DIGITS.search(_TELEMETRY.sub(' ', text)))


def _mask(value, keep=0):
    # Preserve already-validated, bounded metadata only. Never pad with input.
    n = len(value) - keep
    return value[:keep] + b'[redacted]'[:n].ljust(n, b' ')


class Filter:
    def __init__(self, *, local_ui=False):
        self.local_ui = local_ui is True
        self.pending = b''
        self.masked = 0
        self._overflow = False
        self._continuation = True

    def _line(self, line, *, incomplete=False):
        if not line:
            return line
        if incomplete or len(line) > MAX_LINE:
            self.masked += 1
            self._continuation = True
            panic = _PANIC.match(line)
            return _mask(line, panic.end() if panic else 0)
        if line.startswith(b'FXUI'):
            self.masked += 1
            self._continuation = True
            return _mask(line)
        if line.startswith((b'PLR asset /Applications/Preferences.app/AppIcon', *_UI_PREFIXES)):
            asset = _UI_ASSET.fullmatch(line)
            if (asset and int(asset[1]) <= 255) or ui_metric(line): return line
            self.masked += 1
            self._continuation = True
            return _mask(line)
        if line.startswith(b'watchdogd: service-monitoring thread: '):
            if _WD_OK.fullmatch(line) or _WD_WIFI.fullmatch(line):
                return line
            m = _WD_ERR.match(line)
            self.masked += 1
            self._continuation = True
            return _mask(line, m.end() if m else 0)
        if line.startswith(b'Ace6t Wi-Fi survey: '):
            if _WIFI_SURVEY.fullmatch(line):
                return line
            self.masked += 1
            self._continuation = True
            return _mask(line)
        if line.startswith(b'FXLOG ') and b' ace6t-wifi-dhcp[' in line and not _FX.match(line):
            self.masked += 1
            self._continuation = True
            helper = _WIFI_HELPER.fullmatch(line)
            return b'FXLOG [redacted].000 ' + helper[1] if helper else _mask(line)
        if line.startswith((b'PLR SB trap', b'PLR ramdisk', b'PLR data T', b'PLR radio v3', b'PLR MPSS v2')):
            if _checked_diagnostic(line):
                return line
            self.masked += 1
            self._continuation = True
            return _mask(line)
        if line.startswith((b'PLR BB fault ', b'PLR surface bounds ')):
            if _BB.fullmatch(line) or _BOUNDS.fullmatch(line):
                return line
            self.masked += 1
            self._continuation = True
            return _mask(line)
        if self._continuation and not _START.match(line):
            self.masked += 1
            return _mask(line)
        self._continuation = False
        if line.startswith(b'PLR radio'):
            typed = _RADIO.fullmatch(line)
            if (typed and int(typed[1]) <= 255) or _RADIO_BUILD.fullmatch(line):
                return line
            self.masked += 1
            self._continuation = True
            return _mask(line)
        m = _MPSS.fullmatch(line)
        if m and all(int(a) <= b for a, b in zip(m.groups(), (9, 15, 31, 143, 1))):
            return line
        m = _STATUS.match(line)
        if m:
            if m.end() == len(line):
                return line
            self.masked += 1
            self._continuation = True
            return _mask(line, m.end())
        head = _FX.match(line)
        if head:
            body = line[head.end():]
            if head[1] == b'ace6t-touch-state' or body.startswith((b'PLR metal',b'PLR LCS',b'PLR icons',b'PLR graphic')):
                metric=ui_metric(body)
                if metric:
                    kind,fields=metric
                    if kind in PROBE_KINDS and head[1]==b'ace6t-touch-state': return line
                    if kind=='PLR metal v1' and head[1]==UI_NAMES[fields['role']-1].encode(): return line
                self.masked += 1
                self._continuation = True
                return _mask(line)
            if _CATEGORY.fullmatch(body) and (re.fullmatch(_CELL, head[1]) or not _sensitive(head[1])):
                self._continuation = True
                return line
            if not _sensitive(head[1] + b' ' + body):
                return line
        elif not _sensitive(line):
            return line
        self.masked += 1
        self._continuation = True
        # A free-form process or prefix is not trusted. Preserve only a known
        # cellular process header or the fixed panic marker, never its body.
        if head and re.fullmatch(_CELL, head[1]):
            return _mask(line, head.end())
        panic = _PANIC.match(line)
        return _mask(line, panic.end() if panic else 0)

    def push(self, data):
        """Accept arbitrary splits. Output is bounded by this read + MAX_LINE."""
        if self.local_ui:
            return data
        pieces = data.split(b'\n')
        pieces[0] = self.pending + pieces[0]
        out = bytearray()
        for line in pieces[:-1]:
            if self._overflow:
                out.extend(b' ' * len(line))
                self._overflow = False
            elif len(line) > MAX_LINE:
                # A CR belongs to the discarded bytes regardless of read boundaries.
                out.extend(self._line(line, incomplete=True))
            else:
                cr = line.endswith(b'\r')
                out.extend(self._line(line[:-1] if cr else line))
                if cr:
                    out.extend(b'\r')
            out.extend(b'\n')
        self.pending = pieces[-1]
        if self._overflow:
            out.extend(b' ' * len(self.pending))
            self.pending = b''
        elif len(self.pending) > MAX_LINE:
            out.extend(self._line(self.pending, incomplete=True))
            self.pending = b''
            self._overflow = True
        return bytes(out)

    def finish(self):
        line, self.pending = self.pending, b''
        return self._line(line, incomplete=True)
