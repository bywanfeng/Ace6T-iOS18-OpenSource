"""Start one manually requested RAM boot in the current login session.

No login item, schedule, restart on failure, or transfer takeover. Probe only
checks file access, process ownership and output redirection, never USB.
"""
import json, os, plistlib, re, subprocess, sys, time, traceback
from pathlib import Path
from selected import BASE, NONCE, OUT, SHA, now, write_new

def observe():
    """Follow one submitted image. No USB access before the delivery receipt.
    There is no reboot command, recovery write or attempt to reopen the media pipe.
    """
    from selected import read, Handset, connected, TARGET, REFERENCE
    sub=read(OUT/'submitted.json')
    assert sub['requested_nonce']==NONCE and sub['image']==SHA
    if sub.get('mode')=='boot-and-serve':raise SystemExit('No observer for boot-and-serve')
    assert sub['before_hashes']==read(REFERENCE)['before_hashes']
    log=OUT/sub['log']
    end=time.monotonic()+900
    while time.monotonic()<end:
        state=read(log)
        assert state['requested_nonce']==NONCE and state['image']==SHA
        if any(k=='usb_error' for _,k,_ in state['events']):return 4
        if any(k=='volume_receiver' and v==dict(bytes=8659980407,blocks=8262,segments=38,
                                               receiver_digest_check=True) for _,k,v in state['events']):break
        time.sleep(1)
    else:return 3
    print(now(),'PLR18END confirmed, observing ColorOS only')
    report=None
    while time.monotonic()<end:
        time.sleep(4)
        if (BASE/'out/pending').read_text().strip()!=NONCE:return 3
        try:
            p=Handset(connected())
            assert p.identity()==sub['device_identity']
            if p.prop('sys.boot_completed')!='1':continue
            if report is None:
                boot=p.boot()
                assert p.system()==TARGET and boot!=sub['boot_before']
                # Let the original USB worker finish its readback if still active.
                time.sleep(5)
                state=read(log)
                recorded=state.get('boot_after')==boot and state.get('after_hashes')
                hashes=state['after_hashes'] if recorded else p.hashes()
                checks={k:hashes.get(k)==v for k,v in sub['before_hashes'].items()}
                assert p.boot()==boot
                report=dict(boot_id=NONCE,seen=now(),system=TARGET,boot_after=boot,
                            unchanged=checks,source='roundtrip' if recorded else 'read-only observer')
                write_new(OUT/'observed-return.json',report)
                print(now(),'ColorOS',checks)
                if not all(checks.values()):return 5
            assert p.boot()==report['boot_after']
            return 0
        except (RuntimeError,subprocess.SubprocessError):
            continue
    return 3

def worker(mode, token, image, ticket):
    if (token,image)!=(NONCE,SHA): raise SystemExit('pending changed')
    os.chdir(BASE)
    status=OUT/(ticket+'.json')
    # Atomic single-start guard independent of the transport's submitted.json.
    write_new(OUT/(ticket+'.start'),dict(start=now(),pid=os.getpid(),ppid=os.getppid(),mode=mode))
    rc=1
    try:
        if mode=='check':
            assert os.getppid()==1 and os.path.isfile('/dev/fd/1')
            import serve
            assert len(serve.plan())==38
            print('ready: launchd, files and logging. No USB operations.')
            rc=0
        elif mode=='observe':
            rc=observe()
        elif mode=='once':
            assert not (OUT/'submitted.json').exists() and os.getppid()==1
            from roundtrip import run
            run(True)
            rc=0
    except SystemExit as e:
        rc=e.code if type(e.code) is int else 1
        print('roundtrip exit',e.code)
    except Exception:
        traceback.print_exc()
    finally:
        record=dict(boot_id=token,mode=mode,finished=now(),exit_code=rc)
        if mode=='once':
            try:
                result=json.loads((OUT/'boot-result.json').read_text())
                if (result['boot_id'],result['image'])==(token,image):
                    record.update(outcome=result['outcome'],phase=result['phase'],report='boot-result.json')
            except (OSError,ValueError,KeyError):
                record.update(outcome='report-unavailable')
        write_new(status,record)
    return rc

def submit(mode,token):
    if token!=NONCE: raise SystemExit('wrong boot ID')
    if mode=='once' and (OUT/'submitted.json').exists(): raise SystemExit('already submitted')
    if mode=='observe' and not (OUT/'submitted.json').exists(): raise SystemExit('not submitted')
    ticket='worker-'+mode
    if mode=='check':ticket+='-'+os.urandom(4).hex()
    label='local.ace6t.'+token+'.'+ticket
    job=OUT/(ticket+'.plist')
    args=[sys.executable,'-B','-u',str(Path(__file__).resolve()),'--worker',mode,token,SHA,ticket]
    spec=dict(Label=label,ProgramArguments=args,RunAtLoad=True,KeepAlive=False,
              WorkingDirectory=str(BASE),StandardInPath='/dev/null',Umask=0o077,
              StandardOutPath=str(OUT/(ticket+'.log')),StandardErrorPath=str(OUT/(ticket+'.err')),
              EnvironmentVariables={'ADB_LIBUSB':'1','PATH':'/usr/bin:/bin:/usr/sbin:/sbin:/usr/local/bin:/opt/homebrew/bin'})
    # Never place this file in any LaunchAgents directory.
    with job.open('xb') as file: plistlib.dump(spec,file)
    domain='gui/'+str(os.getuid())
    subprocess.run(['/bin/launchctl','bootstrap',domain,str(job)],check=True)
    print(label,OUT/(ticket+'.log'),flush=True)
    for _ in range(80):
        if mode!='check' and (OUT/(ticket+'.start')).exists():return 0
        if (OUT/(ticket+'.json')).exists():
            result=json.loads((OUT/(ticket+'.json')).read_text())
            print(result,flush=True)
            subprocess.run(['/bin/launchctl','bootout',domain+'/'+label],check=False)
            return result['exit_code']
        time.sleep(.15)
    if mode=='check':subprocess.run(['/bin/launchctl','bootout',domain+'/'+label],check=False)
    raise SystemExit('No acknowledgement. Inspect job and logs, do not resubmit.')

if __name__=='__main__':
    if len(sys.argv)==6 and sys.argv[1]=='--worker':
        sys.exit(worker(*sys.argv[2:]))
    if len(sys.argv)==3 and sys.argv[1] in ('--check','--once','--observe') and re.fullmatch('[a-f0-9]{16}',sys.argv[2]):
        sys.exit(submit(sys.argv[1][2:],sys.argv[2]))
    raise SystemExit('independent.py --check|--once|--observe BOOT_ID')
