#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the real delayed Data timer with synthetic time and RAM counters."""
from pathlib import Path
import json, runpy, subprocess, tempfile
root=Path(__file__).resolve().parents[3]
api=runpy.run_path(str(root/'tools/check-plr-ui.py'))
if not __debug__: raise SystemExit('assertions required')
group=(root/'src/volumes/Group.cpp').read_text()
body=group[group.index('thread_call_t dataTimer;'):group.index('bool diskName(')]
src=r'''
#include <cstdio>
#include <cassert>
#include <cstdint>
#include <cstring>
using u64=unsigned long long;
struct plr_volatile_stats { u64 usedBytes, poolBytes, readOps, writeOps, spaceRefusals, allocRefusals, shortCopies; };
static unsigned attempts,armed,created,committed=1,packs;
static uint64_t now,deadline;
static int mode,fail;
static u64 plrDataUs() { return now; }
struct Disk {
    void packIdle() { assert(attempts!=2 && attempts!=3); ++packs; }
    bool tryStats(plr_volatile_stats &s) {
        ++attempts;
        if(attempts==2 || attempts==3) return false;
        s={4096*attempts,1073741824,5,attempts,attempts>=5?1u:0u,0,0};
        return true;
    }
} disk,*pinned[]={&disk};
constexpr unsigned Data=0,THREAD_CALL_PRIORITY_LOW=3,THREAD_CALL_OPTIONS_ONCE=1,NSEC_PER_SEC=1000000000;
#define OSDynamicCast(T,P) (P)
using thread_call_param_t=void*;
using thread_call_t=void (*)(void*,void*);
bool PE_parse_boot_argn(const char *arg,int *value,size_t n) {
    assert(!strcmp(arg,"plr-ui-lag") && n==sizeof(int)); *value=mode; return mode>=0;
}
thread_call_t thread_call_allocate_with_options(thread_call_t cb,void *arg,unsigned pri,unsigned flags){
    assert(pri==3 && flags==1 && !arg); ++created; return fail?nullptr:cb;
}
void clock_interval_to_deadline(unsigned t,unsigned unit,uint64_t *d){
    assert(t==60 && unit==NSEC_PER_SEC); *d=now+60000000;
}
void thread_call_enter_delayed(thread_call_t cb,uint64_t d) {
    assert(cb && d>now); deadline=d; ++armed;
}
''' + body + r'''
int main(){
    for(mode=-1;mode<=2;mode++)if(mode!=1)startDataWatch();
    assert(!created && !armed);
    mode=1;fail=1;startDataWatch();assert(created==1 && !armed);
    fail=0;startDataWatch();assert(created==2 && armed==1);
    for(unsigned n=1;n<=1050;n++){
        now=deadline+(n==7?45000000:0);
        dataTimer(nullptr,nullptr);
        assert(armed==n+1 && deadline==now+60000000);
    }
    assert(attempts==1050 && packs==1048);
}
'''
with tempfile.TemporaryDirectory() as td:
    out=Path(td)/'sample'
    subprocess.run(['xcrun','clang++','-std=c++17','-Werror','-O1','-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all','-x','c++','-','-o',out],input=src.encode(),check=True)
    lines=subprocess.check_output([out]).splitlines()
assert len(lines)==1051 and lines[0]==b'PLR ramwatch unavailable'
for seq,missing,consecutive in (((2,2),1,1),((2,10),8,1),((60,1,61),59,2)):
    h=api['plrui'].Health()
    for n in seq:
        h.feed(lines[2].replace(b'n=2 ',('n=%d '%n).encode()).replace(b'us=120000000 ',('us=%d '%(60000000*n)).encode()))
    result=h.report()
    sample=result['device_observations']['ram']
    assert ('ram_watch_blocked' in result['warnings'])==(consecutive>=2)
    assert sample['watch_gaps']['sequence_missing']==missing
    assert sample['latest']['ramwatch']['n']==max(seq)
    assert sample['consecutive_unavailable']==consecutive
h=api['plrui'].Health()
for row in (b'tx_flush_thread:1: disk3 tx_flush(92) failed, 28, # 92',
            b'obj_write_prepare:1: disk3s1 error setting mapping for write 28',
            b'obj_write_prepare:1: disk3s1 error deleting old mapping 28',
            b'obj_write_prepare:1: disk1s1 error deleting old mapping 28',
            b'FXLOG 3.000 quoted tx_flush_thread:1: disk3 tx_flush(92) failed, 28, # 92'):
    h.feed(row)
assert h.device.report()['ram']['apfs']=={'explicit_enospc':3}
d=api['Diagnostics']()
d.feed(lines[0])
d.feed(lines[1])
d.feed(lines[2])
d.feed(lines[3])
state=d.health.report()
assert {'ram_watch_incomplete','ram_watch_blocked'}<=set(state['warnings'])
assert state['device_observations']['ram']['latest']['last_good_watch']['n']==1
for n,line in enumerate(lines[4:],4):
    if n!=8: d.feed(line)
assert 'ram_watch_blocked' not in d.health.report()['warnings']
disk=b'PLR ramdisk v1 cause=3 usedKiB=1048576 capKiB=1048576 poolKiB=1048576 freePages=0 trim=2 reclaimed=4 zero=8 full=1 alloc=0 short=0'
boot=b'PLR data T120 KiB=1048576/1048576 rd=60 wr=400 full=1 alloc=0 short=0'
slab=b'PLR ramslab v1 us=240000010 poolKiB=258560 pinnedKiB=258560 idleKiB=0 pendingKiB=0 returnedKiB=790016 splitTrim=9 splitZero=8'
for row in (disk,boot,slab,b'PLR ramio v1 us=120000000 op=1 blocks=8 gate_us=10 work_us=20 rc=4',
            b'PLR ramfirst v1 us=120000000 n=460 cause=3 write=1 block=128 blocks=8 usedKiB=1048576 poolKiB=1048576 freePages=0'):
    d.feed(row)
    d.feed(b'FXLOG 1.000 Preferences[5] '+row)
for bad in (slab.replace(b'idleKiB=0',b'idleKiB=16'),disk.replace(b'freePages=0',b'freePages=1'),
            boot.replace(b'wr=400',b'wr=18446744073709551616'),lines[1].replace(b'ok=1',b'ok=0')):
    assert not api['wire'].ui_metric(bad)
d.health.latest_us+=int(api['wire'].ui_metric(lines[-1])[1]['us'])+100000001
r=d.summary()
assert 'ram_watch_stale' in r['health']['warnings']
ram=r['health']['device_observations']['ram']
assert ram['watch_gaps']==dict(unavailable=1,busy_or_offline=2,late_intervals=2,sequence_missing=1)
assert ram['peak_observed']['returnedKiB']==790016 and ram['peak_observed']['splitTrim']==9
assert ram['failure_reports']=={'cause.3':1,'io.4':1} and ram['latest']['data']['t']==120
assert all(r['observed'][k]==1 for k in ('PLR ramdisk v1','PLR data','PLR ramslab v1','PLR ramio v1','PLR ramfirst v1'))
series=r['ram_capacity']['PLR ramwatch v1']
assert series['omitted']==25 and len(series['records'])==1024
assert series['records'][0]['n']==1 and series['records'][-1]['n']==1050
assert r['first_ram_fault']['3']['block']==128 and r['peak_sample_us']['Data.write']==30
json.dumps(r)
print('PASS real timer, simulated 1050 intervals, nonblocking misses, late/missing samples, bounded capacity series and five Data records')
