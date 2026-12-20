#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compare both actual emitters on identical inputs. No log bodies printed or saved."""
import argparse, hashlib, json, struct, subprocess as sp, sys, tempfile
from pathlib import Path

root=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(root/'work/full74'))
import plrui
if not __debug__: raise SystemExit("assertions required")
cli=argparse.ArgumentParser(description=__doc__)
cli.add_argument('--capture',type=Path)
cli.add_argument('--old',type=Path)
args=cli.parse_args()
core=r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include "PlrUiTrace.h"
struct Event {
    uint32_t src; int32_t pid; uint64_t n;
    uint32_t type,level; uint64_t ticks,tid,stamp;
    uint32_t label,size;
};
int main(void) {
    struct Event e;
    _Static_assert(sizeof e==56, "layout");
    while(fread(&e,sizeof e,1,stdin)==1) {
        assert(e.src<=PLR_UI_SOURCES && e.label<4096 && e.size<=8388608);
        char *s=calloc(1,e.label+1), *p=calloc(1,e.size+1);
        assert(s && p && fread(s,1,e.label,stdin)==e.label && fread(p,1,e.size,stdin)==e.size);
        plrUiEmit(e.src,e.pid,e.n,e.type,e.level,e.ticks,e.tid,e.stamp,s,
                  e.size || e.type!=0xffffffff ? p:NULL,e.size);
        free(p);free(s);
    }
    assert(feof(stdin) && !plrUiWriteErrors);
}
"""
def data(s):return s.encode('utf-8','surrogateescape')
def packed(m):
    name=data(m['source'])
    b=data(m['text'])
    return struct.pack('<IiQIIQQQII',m['source_id']-1,m['pid'],m['sequence'],m['event_type'],m['level'],
        m['mach_ticks'],m['thread_id'],m['callback_us'],len(name),len(b))+name+b
def compiled(path,label):
    exe=tmp/label
    sp.run(['xcrun','clang','-std=gnu11','-fblocks','-O2','-fsanitize=address,undefined',
        '-fno-sanitize-recover=all','-I',path/'port-full74/device/package','-x','c','-','-o',exe],
        input=core,text=True,check=True)
    return exe
def replay(rows):
    payload=b''.join(map(packed,rows))
    buf=sp.check_output([new],input=payload)
    m=plrui.Messages()
    decoded=[r for v in buf.splitlines() if (r:=m.feed(v))]
    assert decoded==rows and len(rows)==m.count['messages']
    print('events',len(rows),'references',m.count['references'],'wire_bytes',len(buf),end=' ')
    if args.old:
        prior=sp.check_output([old],input=payload)
        a=plrui.Messages()
        assert [r for v in prior.splitlines() if (r:=a.feed(v))]==rows
        print('v2_bytes',len(prior),'reduction_pct',round((1-len(buf)/len(prior))*100,2))
    else: print()
    return buf.splitlines()
with tempfile.TemporaryDirectory() as folder:
    tmp=Path(folder)
    new=compiled(root,'new')
    if args.old: old=compiled(args.old,'old')
    base=dict(source='local-other',pid=88,source_id=43,truncated=False,formatted=True,kind='error',
              level=16,event_type=1024,text='QMI test 你好 \n\\xFF ( ) '+('Z'*48))
    seq=[dict(base,sequence=i,mach_ticks=4*i,thread_id=100+i,callback_us=42+i) for i in range(1,13)]
    seq[-2].update(pid=89)
    seq[-1].update(callback_us=1100000)
    lines=replay(seq)
    assert sum(v.startswith(b'FXUI v3 ') for v in lines)==8
    missing=plrui.Messages()
    assert [x for v in lines[1:] if (x:=missing.feed(v))]==seq[9:]
    assert missing.count['unresolved_reference']==8
    lost=plrui.Messages()
    assert lost.feed(lines[0])
    assert not lost.feed(lines[1][:-1]+(b'1' if lines[1][-1:]!=b'1' else b'0'))
    assert lost.count['unresolved_reference']==1
    lost.restart()
    assert not lost.feed(lines[1])
    if args.capture:
        f=args.capture/'xnu.log'
        assert f.parent.name=='f4aff8b5186474d0'
        with f.open('rb') as stream:
            assert hashlib.file_digest(stream,'sha256').hexdigest()=='4b62b7ca9c587a4474e63a7ba2b2a4b81267e1628e8e004f9ce382640f556ae6'
            stream.seek(963217175-4*1024**2)
            stream.readline()
            raw=stream.read(4*1024**2)
        m=plrui.Messages()
        rows=[r for v in raw.split(b'\n') if (r:=m.feed(v.rstrip(b'\r'))) and r['formatted']]
        assert len(rows)>1000
        print("R62 formatted sample",end=" ")
        replay(rows)
