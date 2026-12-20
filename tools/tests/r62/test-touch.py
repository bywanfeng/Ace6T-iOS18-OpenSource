#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline regression for the PLR110 HID path and launch-to-UI-slot binding."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import runpy
import subprocess as sp
import tempfile

if not __debug__:
    raise SystemExit('run with assertions')
HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[2]
DEV=ROOT/'port-full74/device'
PKG=DEV/'package'
R60=ROOT/'tools/tests/r60'
BUS=PKG/'PlrTouchTransport.cpp'
lag=runpy.run_path(str(R60/'test-ui-lag.py'))
patch=DEV/'patches/xnu/plr-ui-lag.patch'
ipc=DEV/'patches/xnu/plr-ui-ipc.patch'

def excerpt(src,start,stop):
    assert src.count(start)==1
    i=src.index(start)
    return src[i:src.index(stop,i)]

def host(tmp,env,tree,clock_only=False):
    dev=(PKG/'PlrTouchDevice.cpp').read_text()
    bus=BUS.read_text()
    (tmp/'consumer.inc').write_text(excerpt(dev,'    SInt32 consumerGeneration=', '    static IOReturn process('))
    (tmp/'poll.inc').write_text(excerpt(bus,'struct TouchPoll {','int read_packet('))
    assert 'poll.sample(start,read,mach_absolute_time(),rc,ok,accepted,touching);' in bus
    assert 'poll.pause(4);' in bus and 'poll.pause(2);' in bus and 'poll.configure();' in bus
    assert 'accepted=ok && n.accepted;' in dev
    lag['extract'](patch,ipc,tmp)
    spawn=list(lag['hunks'](patch,lag['EXEC']))[1]
    child=''.join(l[1:] for l in spawn if l.startswith('+'))
    assert 'plr_ui_track(p, imgp->ip_new_thread, plr_name)' in child
    # Exercise the real spawn hook. The existing fixture calls track() directly,
    # which cannot catch the normal posix_spawn branch being bypassed.
    fixtures=(R60/'test-ui-lag.c').read_text().split('int main(void)')[0]
    fixture=fixtures+'''
static void spawn_ui(bool spawn_no_exec,proc_t p,thread_t th,const char *plr_name){
    (void)spawn_no_exec;
    struct image_params{thread_t ip_new_thread;} params={th},*imgp=&params;
''' + child + '''
}
int main(void){
    (void)sample_checks; optin=1;
    current=&jobs[3];
    const char *names[]={"SpringBoard","Preferences","backboardd"};
    for(unsigned i=0;i<3;i++){
        jobs[i]=(struct synthetic){.pid=(int)i+32,.tid=i+101,.state=TH_RUN};
        spawn_ui(true,&jobs[i],&jobs[i],names[i]);
        assert(plr_ui_slots[i].tid==i+101);
    }
    assert(plr_ui_call==plr_ui_sample && wakes==1);
    tick(1000);tick(1250);
    now=1300*NSEC_PER_MSEC;plr_ui_activity();tick(1300);
    for(unsigned i=1;i<=20;i++)tick(1300+i*25);
    for(unsigned i=0;i<3;i++){
        assert(plr_ui_slots[i].history.tid==i+101);
        assert(plr_ui_ipc_find(i+101)==&plr_ui_ipc_slots[i]);
        char role[50];snprintf(role,sizeof role,"slot=%u fg=0 pre=0",i);
        assert(strstr(messages[3+i],role));
    }
    spawn_ui(true,&jobs[0],&jobs[1],names[0]);
    spawn_ui(true,&jobs[0],NULL,names[0]);
    assert(plr_ui_slots[0].tid==101);
    jobs[0].tid=301;
    spawn_ui(false,&jobs[0],&jobs[0],names[0]);tick(1825);
    assert(!plr_ui_ipc_find(101) && plr_ui_ipc_find(301)==&plr_ui_ipc_slots[0]);
    jobs[1].pid=910;jobs[1].tid=501;
    spawn_ui(true,&jobs[1],&jobs[1],names[1]);tick(1850);
    assert(!plr_ui_ipc_find(102) && plr_ui_ipc_find(501)==&plr_ui_ipc_slots[1]);
    puts("PASS ordinary spawn, SETEXEC, UI 0/1/2 active windows, IPC rebind and mismatched thread refusal");
    return 0;
}
'''
    (tmp/'launch.c').write_text(fixture)
    pin=ROOT/'work/board/pinned/UniXNU-ace6t-ios27/board/package'
    cases=[(['clang++','-std=c++17'],HERE/'test-touch.cpp',[tmp/'current.hid']),
           (['clang','-std=c11'],tmp/'launch.c',[])]
    if clock_only:
        cases[0][0].append('-DPLR_CLOCK_ONLY')
    if tree:
        previous=(tree/'kits/plr110/PlrTouchDevice.cpp').read_text()
        if '!hasConsumer(self,4)' in previous:
            (tmp/'previous.inc').write_text(excerpt(previous,'    static int send(','    static IOReturn process('))
            cases.append((['clang++','-std=c++17','-DPLR_PRIOR'],HERE/'test-touch.cpp',[tmp/'previous.hid']))
    for opt,src,args in cases:
        sp.run([*opt,'-I',tmp,'-I',PKG,'-I',pin,'-Wall','-Wextra','-Werror','-O2',
                '-fsanitize=address,undefined','-fno-sanitize-recover=all',src,'-o',tmp/'test'],
               cwd=tmp,env=env,check=True)
        sp.run([tmp/'test',*args],cwd=tmp,env=env,check=True)
    if (tmp/'previous.hid').exists():
        data=(tmp/'current.hid').read_bytes()
        assert len(data)==1001*62 and data==(tmp/'previous.hid').read_bytes()
        print('PASS previous/current synthetic HID bytes',len(data),hashlib.sha256(data).hexdigest())

def objects(tmp,env,tree):
    build=tree/'build'
    rec=build/'xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/bsd/DEVELOPMENT/kern_exec.o.json'
    xnu=json.loads(rec.read_text().strip().rstrip(','))
    src=Path(xnu['file'])
    assert src.resolve()==(tree/'.cache/xnu-work'/lag['EXEC']).resolve()
    body=src.read_text()
    _,spawn,execve=lag['hunks'](patch,lag['EXEC'])
    expected=''.join(l[1:] for l in spawn if l[0] in ' +')
    prior=''.join(l[1:] for l in spawn if l[0]==' ') # retained context only
    old_guard='\t\t\tif (!spawn_no_exec && imgp) {\n\t\t\t\tplr_ui_track(p, imgp->ip_new_thread, plr_name);\n\t\t\t}\n'
    marker='\t\t\tprintf("PLR exec %d %s\\n", proc_getpid(p), plr_name);\n'
    if expected not in body:
        old=prior.replace(marker,marker+old_guard)
        assert body.count(old)==1 and marker in old
        body=body.replace(old,expected)
    assert body.count(expected)==1 and old_guard not in body
    assert ''.join(l[1:] for l in execve if l[0] in ' +') in body
    main=body.index('spawn_no_exec = TRUE;')
    assert main<body.index('p = (proc_t)get_bsdthreadtask_info(imgp->ip_new_thread);',main)<body.index(expected)
    assert body.index(expected)<body.index('thread_deallocate(imgp->ip_new_thread);',main)
    dest=tmp/src.name
    dest.write_text(body)
    def compile_source(args,source,cwd):
        assert args[3]=='-o' and args.count('-o')==1
        assert '--target=arm64e-apple-ios18.6.0' in args
        assert not any(x.startswith(('-M','@','-load','-plugin','-save-temps','-serialize-diagnostics')) for x in args)
        args=list(args)
        obj=tmp/(source.stem+'.o')
        args[2],args[4]=str(source),str(obj)
        sp.run(args,cwd=cwd,env=env,check=True)
        data=obj.read_bytes()
        print('PASS arm64e 22G100',obj.name,len(data),hashlib.sha256(data).hexdigest())
        return obj
    exe=compile_source(xnu['arguments']+['-iquote',str(src.parent)],dest,xnu['directory'])
    assert b'PLR uilag v1 ' in exe.read_bytes()
    record=json.loads((build/'plr-touch/build.json').read_bytes())
    objects={}
    for name in ('PlrTouchDevice.cpp','PlrTouchTransport.cpp'):
        row=next(x for x in record['records'] if Path(x['source']).name==name)
        objects[name]=compile_source(row['args']+['-Werror','-iquote',str(PKG)],BUS if name==BUS.name else PKG/name,Path(row['recipe']).parent)
    dev,bus=objects.values()
    imported=sp.check_output(['nm','-uj',bus],env=env).splitlines()
    exported=sp.check_output(['nm','-gUj',dev],env=env).splitlines()
    assert any(b'plr_touch_publish_contacts' in s and s in exported for s in imported)
    assert b'_ace6t_publish_physical_touch' in exported
    assert {b'_assert_wait_deadline',b'_thread_block',b'_plr_last_hid'}.issubset(imported)
    assert all(b'PLR '+field+b' v1 ' in bus.read_bytes() for field in (b'touchio',b'touchstat',b'touchmark'))
    assert b'IORegistryEntry18getGenerationCountEv' in sp.check_output(['nm','-uj',dev],env=env)
    dispatch=runpy.run_path(str(ROOT/'scripts/macho_methods.py'))['dispatch']
    slots=json.loads((ROOT/'work/island/hid-device-22G100-d74ap.json').read_bytes())['slots']
    for name in ('__ZTV14PlrTouchDevice','__ZTV15PlrButtonDevice'):
        methods=dispatch(dev,name)
        assert len(methods)==len(slots)==207
        for (symbol,attr),(_,div) in zip(methods,slots):
            assert attr==(1,0,int(div,16),1) and 'pure_virtual' not in symbol
    print('PASS 207 + 207 HID vtable slots, publish symbol and touchio record')

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    group=ap.add_mutually_exclusive_group()
    group.add_argument('--clock-only',action='store_true',help='test schedule and UI binding without the external S3910 header')
    group.add_argument('--tree',type=Path,help='optional local 22G100 XNU build tree for isolated arm64e checks')
    args=ap.parse_args()
    with tempfile.TemporaryDirectory(dir=HERE,prefix='.touch-') as t:
        tmp=Path(t)
        env=dict(os.environ,TMPDIR=t,CLANG_MODULE_CACHE_PATH=t+'/cache')
        host(tmp,env,args.tree,args.clock_only)
        if args.tree: objects(tmp,env,args.tree.resolve())
if __name__=='__main__':main()
