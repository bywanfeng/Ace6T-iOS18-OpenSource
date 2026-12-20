#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Host only. Simulate a stopped emitter, an offline burst and diagnostic reports."""
import json
from pathlib import Path
import runpy
import subprocess as sp
import sys
import tarfile
import tempfile

if not __debug__:
    sys.exit("assertions required")
HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
PKG = ROOT/'port-full74/device/package'
device = runpy.run_path(str(PKG.parent/'scripts/build-plr-userspace.py'))
host = runpy.run_path(str(ROOT/'tools/check-plr-ui.py'))
wire = host['wire']
usb = runpy.run_path(str(HERE.parent/'r60/test-usb-log.py'))

def run_c(tmp,name,src,is_objc=False):
    f=tmp/(name+('.m' if is_objc else '.c'))
    f.write_text(src)
    out=tmp/name
    opts=['-fobjc-arc','-framework','Foundation'] if is_objc else ['-std=c11']
    sp.run(['xcrun','clang','-O1','-Wall','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all',
            '-I',str(tmp),'-I',str(PKG),*opts,f,'-o',out],check=True,timeout=45)
    return sp.check_output([out],timeout=15)

def monitor(tmp):
    (tmp/'generated.m').write_text(device['make_logdump_source'](True))
    output=run_c(tmp,'monitor',r"""
#define main plrHostFixtureMain
#include "generated.m"
#undef main
#include <assert.h>
int main(void) {
    assert(plrUiStart());
    dispatch_semaphore_t go=dispatch_semaphore_create(0);
    dispatch_semaphore_t held=dispatch_semaphore_create(0);
    dispatch_async(plrUiQueue,^{
        dispatch_semaphore_signal(held);
        dispatch_semaphore_wait(go, DISPATCH_TIME_FOREVER);
    });
    assert(!dispatch_semaphore_wait(held,dispatch_time(DISPATCH_TIME_NOW,NSEC_PER_SEC)));
    uint64_t ts=plrUiArrival(false,0);
    char *entry=strdup("synthetic context");
    plrUiDispatch(0,"backboardd",45,0x400,0,32,19,entry,strlen(entry),entry,ts);
    plrUiProgress(1);
    dispatch_semaphore_signal(go);
    dispatch_sync(plrUiQueue,^{plrUiHeartbeat();});
    fflush(stdout);
    plrUiProgress(1);
    return 0;
}
""",True)
    rows=output.splitlines()
    monitors=[wire.ui_metric(x)[1] for x in rows if x.startswith(b'PLR uimon ')]
    assert len(monitors)==2 and all(x['last_us'] and x['callbacks']==1 for x in monitors)
    assert not monitors[0]['beat_us'] and not monitors[0]['emitter_us']
    assert monitors[1]['beat_us']>=monitors[1]['emitter_us']>=monitors[1]['last_us']
    assert sum(b'synthetic context' in x for x in rows)==1
    print('PASS monitor advanced during held dispatch queue, original entry once, heartbeat and writer resumed')
    return rows

def burst(tmp):
    text=(PKG/'PlrUsbLog.c').read_text()
    assert 'size_t capacity=4u*1024u*1024u;' in text and 'capacity=1024u*1024u;' in text
    with tarfile.open(usb['ARCHIVE']) as t:
        (tmp/'QcomUsbBuffer.h').write_bytes(t.extractfile(usb['PIN']+'kernel/QcomUsbBuffer.h').read())
    q=text[text.index('#include "QcomUsbBuffer.h"'):text.index('static unsigned plr_usb_interval_ms')]
    body=r"""
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
""" + q + r"""
static size_t out;
static size_t sink(void *ctx,const void *p,size_t n){
    for(size_t i=0;i<n;++i) assert(((const unsigned char*)p)[i]==(unsigned char)(out+i));
    out+=n;
    return n;
}
static void check(size_t capacity){
    struct soc_usb_buffer b={0};
    b.capacity=capacity;
    b.data=malloc(capacity);assert(b.data);
    b.head=b.tail=capacity-39;
    unsigned char line[256];
    for(unsigned i=0;i<256;i++) line[i]=(unsigned char)i;
    const size_t total=3u*1024u*1024u;
    for(unsigned i=0;i<total;i+=256) (void)plr_backlog_append(&b,line,256);
    out=0;
    while(b.used) assert(plr_backlog_consume(&b,sink,NULL,4096)>0);
    assert(b.high_water==(capacity<total?capacity:total));
    assert(out==b.high_water && b.accepted==out && b.overflow==total-out && !b.contended);
    printf("synthetic burst %zu capacity %zu dropped %zu\n",total,capacity,(size_t)b.overflow);
    free(b.data);
}
int main(void){check(1048576);check(4194304);return 0;}
"""
    print(run_c(tmp,'burst',body).decode().strip())

def reader(rows):
    diag=host['Diagnostics']()
    samples=[
        b'PLR usbq v1 pending=3145728 peak=4000000 capacity=4194304',
        b'PLR wlanrx v1 pipe=0 fault=4',b'PLR wlanrx v1 pipe=2 drop=1 count=4',
        b'PLR wlanstop v1 on=1 joining=1 linked=0',b'PLR wlandaemon v1 present=1 replaced=0',
        b'PLR wlanidle v1 status=100 phase=49',
        b'PLR joinrx v1 gen=6 tier=2 phase=60 rc=60 skip1=0 skip3=1 busy=0 returns=1',
        b'PLR aroute v1 file=5 records=133 packets=17 max=3952 rc=0 ms=500 sent=0 play=0',
        b'PLR acredit v1 ms=100 online=1 tx40=1 gpr=1 need=3952 sent=0',
        b'PLR touchio v1 first_us=10 last_us=100 reads=3 accepted=2 errors=0 fast=2 read_peak_us=56 dispatch_peak_us=40']
    for line in samples:
        assert wire.ui_metric(line),line
        assert not wire.ui_metric(line+b' trailing')
    for line in rows+samples:
        diag.feed(line)
    s=diag.summary()
    assert s['observed']['PLR wlanrx v1']==2
    assert s['last']['PLR joinrx v1']['gen']==6 and s['last']['PLR uimon v1']['beat_us']
    assert s['peak_sample_us']['Touch.read_peak_us']==56
    assert s['health']['usb_peak_by_capacity']=={'4194304':4000000}
    assert not wire.ui_metric(samples[0].replace(b'4000000',b'4194305'))
    assert not wire.ui_metric(samples[-1].replace(b'last_us=100',b'last_us=9'))
    assert not wire.ui_metric(samples[-4].replace(b'busy=0',b'busy=3'))
    print('PASS full reader, both wlanrx forms, bounds and telemetry only')

with tempfile.TemporaryDirectory() as name:
    folder=Path(name)
    reader(monitor(folder))
    burst(folder)
