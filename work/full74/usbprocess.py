"""Isolate macOS libusb teardown from the ColorOS return observer.

4CA4 closed both USB handles and wrote the final receipt. libusb_exit
then waited for a hotplug thread which was itself waiting on a mutex.
There is no join deadline until *after* interface, handle and log close.
"""
from contextlib import redirect_stdout
import json,subprocess as sp,sys
from selected import OUT,BASE,NONCE,SHA,read,connected,sha
import serve

def child():
    sub=read(OUT/'submitted.json')
    assert sub['requested_nonce']==NONCE and sub['image']==SHA
    assert not (OUT/'usb-transfer.jsonl').exists()
    channel=sys.stdout
    def send(key,value):
        print(json.dumps([key,value],separators=(',',':')),file=channel,flush=True)
    def drain(ok):
        exc=sys.exc_info()[1]
        send('_teardown',None if ok else (type(exc).__name__+' '+str(exc)[:160]))
    with redirect_stdout(sys.stderr):
        serve.listen(serve.plan(),send,lambda: False,draining=drain)

def collect(proc,note,timeout=5):
    for line in proc.stdout:
        key,value=json.loads(line)
        if key!='_teardown':
            note(key,value)
            continue
        # This sentinel is emitted by the host, never by a device frame.
        try:rc=proc.wait(timeout=timeout)
        except sp.TimeoutExpired:
            proc.terminate()
            try:proc.wait(timeout=2)
            except sp.TimeoutExpired:
                proc.kill()
                proc.wait()
            note('usb_context_exit_timeout',dict(interfaces_closed=True,seconds=timeout))
            rc=0
        if value is not None:raise serve.Fault(value)
        if rc:raise serve.Fault('libusb process exit '+str(rc))
        return
    raise serve.Fault('libusb process ended without close notification')

def transfer(rows,note):
    assert rows==serve.plan()
    with sp.Popen([sys.executable,'-B','-u',str(BASE/'usbprocess.py'),NONCE],
                  cwd=BASE,stdout=sp.PIPE,text=True,stdin=sp.DEVNULL) as proc:
        collect(proc,note)

if __name__=='__main__':
    if sys.argv[1:]!=[NONCE]:raise SystemExit('expected the submitted boot ID')
    child()
